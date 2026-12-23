#define _GNU_SOURCE
#include "x3d_internal.h"

const sulfur_x3d_node *x3d_internal_resolved_node(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *container, bool allow_use)
{
    if (node->container_field != NULL && strcmp(node->container_field, container) != 0) {
        x3d_internal_unsupported(conversion, node, "containerField", "Unsupported node placement");
        return NULL;
    }
    if (node->use == NULL) {
        return node;
    }
    if (!allow_use) {
        x3d_internal_unsupported(conversion, node, "USE", "USE is unavailable for this node type");
        return NULL;
    }
    if (node->use_target != SULFUR_X3D_NO_NODE && node->use_target > node->id &&
        x3d_internal_token_in("Coordinate CoordinateDouble",node->type)) {
        x3d_internal_conversion_warning(conversion,node,"USE","Resolved a forward coordinate reference",SULFUR_X3D_DIAGNOSTIC_REFERENCE, true);
    }
    return sulfur_x3d_get_node(conversion->document, node->use_target);
}

float x3d_internal_document_number(const struct conversion *conversion, const sulfur_x3d_node *node,
    const char *name, float fallback)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, node->id, name);
    return field == NULL ? fallback : (float)field->value.numbers[0];
}

bool x3d_internal_document_boolean(const struct conversion *conversion, const sulfur_x3d_node *node, const char *name)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, node->id, name);
    return field == NULL || field->value.boolean;
}

sulfur_vec3f x3d_internal_document_vector(const struct conversion *conversion, const sulfur_x3d_node *node,
    const char *name, sulfur_vec3f fallback)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, node->id, name);
    return field == NULL ? fallback : (sulfur_vec3f){(float)field->value.numbers[0],
        (float)field->value.numbers[1], (float)field->value.numbers[2]};
}

bool x3d_internal_version_four(const struct conversion *conversion)
{
    return sulfur_x3d_get_information(conversion->document)->version[0] == '4';
}

static sulfur_status shape_resources(struct conversion *conversion, const sulfur_x3d_node *shape,bool direct)
{
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_node *geometry = direct ? shape : NULL, *appearance = NULL;
    if (!direct) x3d_internal_inspect_fields(conversion, shape, "bboxCenter bboxSize visible castShadow");
    for (const sulfur_x3d_node *child = direct ? NULL : sulfur_x3d_get_node(document, shape->first_child); child != NULL;
         child = sulfur_x3d_get_node(document, child->next_sibling)) {
        if (x3d_internal_primitive_type(child->type) != X3D_UNKNOWN || x3d_internal_explicit_geometry(child->type) != NULL ||
            strcmp(child->type, "Text") == 0 || strcmp(child->type, "ElevationGrid") == 0 ||
            strcmp(child->type, "Extrusion") == 0 || x3d_internal_planar_geometry(child->type) != X3D_PLANAR_NONE ||
            x3d_internal_nurbs_renderable(child->type)) {
            const sulfur_x3d_node *resolved = x3d_internal_resolved_node(conversion, child, "geometry", true);
            if (resolved != NULL && geometry != NULL) {
                return x3d_internal_invalid_field(conversion, child, "containerField", "Shape can contain only one geometry");
            }
            if (resolved != NULL) {
                geometry = resolved;
            }
        } else if (strcmp(child->type, "Appearance") == 0) {
            const sulfur_x3d_node *resolved = x3d_internal_resolved_node(conversion, child, "appearance", true);
            if (resolved != NULL && appearance != NULL) {
                return x3d_internal_invalid_field(conversion, child, "containerField", "Shape can contain only one Appearance");
            }
            if (resolved != NULL) {
                appearance = resolved;
            }
        } else {
            x3d_internal_unsupported(conversion, child, NULL, "Unsupported Shape child");
        }
    }

    struct x3d_binding *binding = &conversion->model->bindings[shape->id];
    sulfur_status status = x3d_internal_resolve_appearance(conversion, appearance, &binding->published);
    if (status != SULFUR_STATUS_SUCCESS || geometry == NULL) {
        return status;
    }
    status = x3d_internal_resolve_geometry(conversion, geometry);
    if (status == SULFUR_STATUS_SUCCESS) {
        struct x3d_mesh *mesh = conversion->model->bindings[geometry->id].geometry;
        binding->published.font_style = conversion->model->bindings[geometry->id].published.font_style;
        if (mesh != NULL && (mesh->asset.section_count != 0 || mesh->extrusion != NULL)) {
            binding->shape_geometry = mesh;
            binding->next_shape = mesh->first_shape;
            mesh->first_shape = shape->id;
        }
    }
    return status;
}

sulfur_scene_mesh x3d_internal_scene_mesh_descriptor(const struct x3d_mesh *mesh)
{
    static const uint32_t front_slots[6] = {0};
    static const uint32_t back_slots[6] = {1, 1, 1, 1, 1, 1};
    return (sulfur_scene_mesh){.name = mesh->geometry_type != NULL ? mesh->geometry_type : "X3D primitive",
        .geometry = mesh->asset, .material_slots = front_slots, .shared_materials = mesh->shared_materials,
        .back_material_slots = back_slots,
        .source_mappings = mesh->extrusion != NULL ? &mesh->extrusion->mappings : NULL};
}

static sulfur_status publish_mesh(struct conversion *conversion, struct x3d_binding *resource,
    uint32_t *slots, uint32_t *used)
{
    sulfur_x3d *model = conversion->model;
    struct x3d_mesh *mesh = resource->geometry;
    uint32_t count = 0;
    for (uint32_t shape = mesh->first_shape; shape != UINT32_MAX; shape = model->bindings[shape].next_shape) {
        const sulfur_x3d_binding *binding = &model->bindings[shape].published;
        const uint32_t materials[] = {binding->material, binding->back_material};
        for (unsigned side = 0; side < 2; ++side) {
            const uint32_t material = materials[side];
            if (material != UINT32_MAX && slots[material] == UINT32_MAX) {
                slots[material] = count;
                used[count++] = material;
            }
        }
    }
    mesh->local_materials = calloc(count, sizeof(*mesh->local_materials));
    mesh->shared_materials = calloc(count, sizeof(*mesh->shared_materials));
    if (mesh->local_materials == NULL || mesh->shared_materials == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < count; ++i) {
        mesh->shared_materials[i] = used[i];
        mesh->local_materials[i] = conversion->materials[used[i]];
    }
    if (mesh->explicit_mesh != NULL) {
        if (mesh->asset.section_count > sizeof(mesh->sections) / sizeof(*mesh->sections)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        memcpy(mesh->sections, mesh->asset.sections, mesh->asset.section_count * sizeof(*mesh->sections));
        mesh->asset.sections = mesh->sections;
    }
    for (uint32_t i = 0; i < mesh->asset.section_count; ++i) {
        mesh->sections[i].material = 0;
        if (mesh->primitive != NULL) {
            const bool surface = mesh->sections[i].topology == SULFUR_MESH_TRIANGLES;
            mesh->sections[i].double_sided = surface && !mesh->solid;
            mesh->sections[i].single_sided = surface && mesh->solid;
            mesh->sections[i].unlit_uses_emissive = !surface;
        }
    }
    const sulfur_x3d_field *mapping = sulfur_x3d_find_field(conversion->document, resource->published.texcoord, "mapping");
    mesh->asset.texcoord_name = mapping != NULL && mapping->value.strings[0][0] != '\0' ? mapping->value.strings[0] : NULL;
    mesh->asset.materials = mesh->local_materials;
    mesh->asset.material_count = count;
    mesh->asset.images = conversion->composition->images;
    mesh->asset.image_count = conversion->composition->image_count;
    const sulfur_scene_mesh descriptor = x3d_internal_scene_mesh_descriptor(mesh);
    sulfur_status status = sulfur_scene_add_mesh(model->scene, &descriptor, &mesh->index);
    if (status == SULFUR_STATUS_SUCCESS) {
        resource->published.mesh = mesh->index;
    }
    for (uint32_t shape = mesh->first_shape; shape != UINT32_MAX && status == SULFUR_STATUS_SUCCESS;
         shape = model->bindings[shape].next_shape) {
        sulfur_x3d_binding *binding = &model->bindings[shape].published;
        sulfur_scene_node definition = *sulfur_scene_get_definition(model->scene, binding->definition);
        const uint32_t materials[] = {slots[binding->material],
            binding->back_material == UINT32_MAX ? UINT32_MAX : slots[binding->back_material]};
        definition.mesh = mesh->index;
        definition.materials = materials;
        definition.material_count = 2;
        definition.material_coverage = binding->coverage;
        if (binding->appearance != UINT32_MAX) {
            definition.appearance_texture = model->bindings[binding->appearance].texture;
            definition.line_width = model->bindings[binding->appearance].line_width;
            x3d_internal_inspect_texture_mappings(conversion, binding, &mesh->asset);
        }
        if (binding->texture_transform != UINT32_MAX) {
            definition.appearance_texture_transform = &model->bindings[binding->texture_transform].uv_transform;
        }
        if (mesh->rebased) {
            definition.placement = (sulfur_scene_placement){.enabled = true, .position = mesh->origin};
        }
        status = sulfur_scene_set_definition(model->scene, binding->definition, &definition);
        binding->mesh = mesh->index;
        binding->coord = resource->published.coord;
        binding->normal = resource->published.normal;
        binding->color = resource->published.color;
        binding->texcoord = resource->published.texcoord;
    }
    for (uint32_t i = 0; i < count; ++i) {
        slots[used[i]] = UINT32_MAX;
    }
    return status;
}

static sulfur_status publish_resources(struct conversion *conversion)
{
    const uint32_t count = conversion->material_count;
    if (conversion->model->meshes == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t *scratch = calloc((size_t)count, 2 * sizeof(*scratch));
    if (scratch == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < count; ++i) {
        scratch[i] = UINT32_MAX;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < conversion->model->binding_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct x3d_binding *binding = &conversion->model->bindings[i];
        if (binding->geometry != NULL &&
            (binding->geometry->asset.section_count != 0 || binding->geometry->extrusion != NULL)) {
            if (binding->geometry->index == UINT32_MAX) status = publish_mesh(conversion,binding,scratch,scratch+count);
            else binding->published.mesh = binding->geometry->index;
        }
    }
    free(scratch);
    return status;
}

sulfur_vec3d x3d_internal_transform_vector(const struct conversion *conversion, const sulfur_x3d_node *node,
    const char *name, sulfur_vec3d fallback)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, node->id, name);
    return field == NULL ? fallback :
        (sulfur_vec3d){field->value.numbers[0], field->value.numbers[1], field->value.numbers[2]};
}

sulfur_status x3d_internal_transform_rotation(struct conversion *conversion, const sulfur_x3d_node *node,
    const char *name, sulfur_quatd *rotation)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, node->id, name);
    *rotation = sulfur_quatd_identity();
    if (field == NULL || field->value.numbers[3] == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    const double *values = field->value.numbers;
    const double angle = values[3] * conversion->angle_unit;
    const sulfur_status status =
        sulfur_quatd_from_axis_angle((sulfur_vec3d){values[0], values[1], values[2]}, angle, rotation);
    return status == SULFUR_STATUS_SUCCESS ? status :
        x3d_internal_invalid_field(conversion, node, name, "A nonzero rotation requires a nonzero axis");
}

static sulfur_status spatial_transform(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_scene_node *definition)
{
    sulfur_spatial_transform transform = {
        .translation = x3d_internal_transform_vector(conversion, node, "translation", (sulfur_vec3d){0}),
        .center = x3d_internal_transform_vector(conversion, node, "center", (sulfur_vec3d){0}),
        .scale = x3d_internal_transform_vector(conversion, node, "scale", (sulfur_vec3d){1, 1, 1}),
    };
    sulfur_status status = x3d_internal_transform_rotation(conversion, node, "rotation", &transform.rotation);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = x3d_internal_transform_rotation(conversion, node, "scaleOrientation", &transform.scale_orientation);
    }
    sulfur_mat4d local;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_spatial_f64(&transform, &local);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_vec3d origin = {local.m[3], local.m[7], local.m[11]};
        status = sulfur_transform_relative_f32(local, origin, &definition->local);
        definition->placement = (sulfur_scene_placement){.enabled = true, .position = origin};
        definition->rest.rotation = (sulfur_quatf){(float)transform.rotation.x,(float)transform.rotation.y,
            (float)transform.rotation.z,(float)transform.rotation.w};
        definition->separate_rotation = true;
        definition->visible &= transform.scale.x != 0 && transform.scale.y != 0 && transform.scale.z != 0;
    }
    return status;
}

static sulfur_status bounds_hint(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_x3d_binding *binding)
{
    const sulfur_vec3f center = x3d_internal_document_vector(conversion, node, "bboxCenter", (sulfur_vec3f){0});
    const sulfur_vec3f size = x3d_internal_document_vector(conversion, node, "bboxSize", (sulfur_vec3f){-1, -1, -1});
    if ((size.x < 0 || size.y < 0 || size.z < 0) && !(size.x == -1 && size.y == -1 && size.z == -1)) {
        return x3d_internal_invalid_field(conversion, node, "bboxSize", "Bounds size must be nonnegative or -1 -1 -1");
    }
    binding->bounds_center = center;
    binding->bounds_size = size;
    binding->has_bounds = size.x >= 0;
    return SULFUR_STATUS_SUCCESS;
}

bool x3d_internal_hanim_transform(const char *type)
{
    return x3d_internal_token_in("HAnimHumanoid HAnimJoint HAnimSite",type);
}

bool x3d_internal_event_utility(const char *type)
{
    return x3d_internal_token_in("BooleanFilter BooleanToggle TimeTrigger BooleanTrigger IntegerTrigger IntegerSequencer", type);
}

sulfur_status x3d_internal_spatial_definition(struct conversion *conversion, const sulfur_x3d_node *source,
    const char *container, uint32_t depth, uint32_t *out)
{
    *out = UINT32_MAX;
    if (x3d_internal_token_in("ROUTE IMPORT EXPORT ProtoDeclare ExternProtoDeclare NurbsSet HAnimMotion",source->type) || x3d_internal_interpolator_type(source->type) != NULL ||
        x3d_internal_event_utility(source->type) || x3d_internal_metadata_node(source)) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (strcmp(source->type, "WorldInfo") == 0) {
        const sulfur_x3d_node *node = x3d_internal_resolved_node(conversion, source, "children", true);
        if (node != NULL && source->use == NULL) {
            x3d_internal_inspect_fields(conversion, node, "title info");
            x3d_internal_inspect_children(conversion, node);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    const bool direct = container != NULL && strcmp(container,"skin") == 0 && x3d_internal_explicit_geometry(source->type) != NULL;
    const bool shape = direct || strcmp(source->type, "Shape") == 0;
    const bool anchor = strcmp(source->type,"Anchor") == 0;
    const bool humanoid = strcmp(source->type,"HAnimHumanoid") == 0;
    const bool joint = strcmp(source->type,"HAnimJoint") == 0;
    const bool segment = strcmp(source->type,"HAnimSegment") == 0;
    const bool hanim = segment || x3d_internal_hanim_transform(source->type);
    const bool transform = strcmp(source->type, "Transform") == 0 || (hanim && !segment);
    const bool collision = strcmp(source->type, "Collision") == 0;
    const bool lod = strcmp(source->type, "LOD") == 0;
    const bool billboard = strcmp(source->type,"Billboard") == 0;
    const bool navigation = strcmp(source->type,"NavigationInfo") == 0;
    const bool textured_background = strcmp(source->type,"TextureBackground") == 0;
    const bool background = textured_background || strcmp(source->type,"Background") == 0;
    const bool time_sensor = strcmp(source->type,"TimeSensor") == 0;
    const enum x3d_sensor_kind sensor = x3d_internal_sensor_kind(source->type);
    const bool sound = x3d_internal_audio_group_node(source->type);
    const bool audio_source = x3d_internal_audio_source_node(source->type);
    const bool local_fog = strcmp(source->type,"LocalFog") == 0;
    const bool fog = local_fog || strcmp(source->type,"Fog") == 0;
    const bool viewpoint_group = strcmp(source->type, "ViewpointGroup") == 0;
    const bool switch_node = strcmp(source->type,"Switch") == 0;
    const bool group = strcmp(source->type, "Group") == 0 || collision || lod || billboard || viewpoint_group || switch_node || anchor || segment;
    const bool viewpoint = strcmp(source->type, "Viewpoint") == 0 || strcmp(source->type, "OrthoViewpoint") == 0;
    const bool inline_node = strcmp(source->type, "Inline") == 0;
    const sulfur_light_type light_type = x3d_internal_authored_light_type(source);
    const bool authored_light = light_type != SULFUR_LIGHT_UNSUPPORTED;
    if (!shape && !transform && !group && !viewpoint && !authored_light && !inline_node && !navigation && !background && !fog && !time_sensor && !sound && !audio_source && sensor == SENSOR_NONE) {
        x3d_internal_unsupported(conversion, source, NULL, "Unsupported grouping child");
        return SULFUR_STATUS_SUCCESS;
    }
    if (audio_source) {
        uint32_t clip;
        const sulfur_status status = x3d_internal_audio_clip_definition(conversion,source,&clip);
        if (status == SULFUR_STATUS_SUCCESS && clip != UINT32_MAX) *out = conversion->model->audio_clips[clip].definition;
        return status;
    }
    if (sound && strcmp(source->type,"Sound") != 0 && !x3d_internal_version_four(conversion)) {
        x3d_internal_unsupported(conversion,source,NULL,"This audio node requires X3D 4.0");
        return SULFUR_STATUS_SUCCESS;
    }
    const bool proxy = source->container_field != NULL && strcmp(source->container_field,"proxy") == 0;
    const bool dedicated_navigation = navigation && source->container_field != NULL &&
        strcmp(source->container_field,"navigationInfo") == 0;
    const sulfur_x3d_node *node = x3d_internal_resolved_node(conversion,source,container != NULL ? container : proxy ? "proxy" :
        dedicated_navigation ? "navigationInfo" : "children",true);
    if (node == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_x3d_binding *binding = &conversion->model->bindings[node->id].published;
    if (binding->definition != UINT32_MAX) {
        *out = binding->definition;
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status active = x3d_internal_composition_status(conversion->composition);
    if (active != SULFUR_STATUS_SUCCESS) {
        return active;
    }
    if (depth > X3D_SCENE_DEPTH) {
        x3d_internal_conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, source, NULL,
            "Scene depth limit exceeded");
        return SULFUR_STATUS_INVALID_RANGE;
    }

    if (viewpoint) {
        const sulfur_status status = x3d_internal_viewpoint_from_document(conversion, node, &binding->definition);
        if (status == SULFUR_STATUS_SUCCESS) {
            *out = binding->definition;
        }
        return status;
    }
    sulfur_scene_node definition = sulfur_scene_node_default();
    if (switch_node) {
        const sulfur_x3d_field *choice = sulfur_x3d_find_field(conversion->document,node->id,"whichChoice");
        definition.switch_node = true;
        definition.switch_choice = choice != NULL ? choice->value.integers[0] : -1;
    }
    definition.id = node->id;
    definition.name = node->def != NULL ? node->def : node->type;
    definition.joint = joint;
    if (hanim) {
        const sulfur_x3d_field *name = sulfur_x3d_find_field(conversion->document,node->id,"name");
        if (name != NULL && name->value.strings[0][0] != '\0') {
            definition.name = name->value.strings[0];
        }
        const sulfur_x3d_field *display = sulfur_x3d_find_field(conversion->document,node->id,"bboxDisplay");
        if (display != NULL && display->value.boolean) {
            x3d_internal_unsupported(conversion,node,"bboxDisplay","Bounding box visualization is unavailable");
        }
        if (humanoid) {
            const sulfur_x3d_field *loa = sulfur_x3d_find_field(conversion->document,node->id,"loa");
            if (loa != NULL && (loa->value.integers[0] < -1 || loa->value.integers[0] > 4)) {
                return x3d_internal_invalid_field(conversion,node,"loa","Level of articulation must be between -1 and 4");
            }
        }
    }
    sulfur_scene *scene = conversion->model->scene;
    if (authored_light) {
        sulfur_status status = x3d_internal_light_from_document(conversion, node, light_type, definition.name,
            &definition.light);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_scene_add_definition(scene, &definition, &binding->definition);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            binding->light = definition.light;
            *out = binding->definition;
        }
        return status;
    }
    if (sensor != SENSOR_NONE && sensor != SENSOR_COLLISION) {
        x3d_internal_inspect_fields(conversion,node,"enabled description autoOffset axisRotation minPosition maxPosition offset "
            "diskAngle minAngle maxAngle deletionAllowed center size targetObject timeOut watchList");
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child); child != NULL;
            child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
            if (strncmp(child->type,"Metadata",8) == 0) continue;
            if (sensor == SENSOR_TRANSFORM && child->container_field != NULL &&
                strcmp(child->container_field,"targetObject") == 0) continue;
            if (sensor == SENSOR_LOAD && (child->container_field == NULL || strcmp(child->container_field,"watchList") == 0)) continue;
            x3d_internal_unsupported(conversion,child,NULL,"Unsupported sensor child");
        }
        const sulfur_status status = sulfur_scene_add_definition(scene,&definition,&binding->definition);
        if (status == SULFUR_STATUS_SUCCESS) *out = binding->definition;
        return status;
    }
    if (sound) {
        const sulfur_status status = x3d_internal_sound_definition(conversion,node,&definition,depth,&binding->definition);
        if (status == SULFUR_STATUS_SUCCESS) *out = binding->definition;
        return status;
    }
    if (time_sensor) {
        sulfur_time_sensor_inputs inputs;
        sulfur_status status = x3d_internal_time_sensor_from_document(conversion, node, &inputs,
            &definition.time_sensor_description);
        if (status == SULFUR_STATUS_SUCCESS) {
            definition.time_sensor = &inputs;
            status = sulfur_scene_add_definition(scene,&definition,&binding->definition);
        }
        if (status == SULFUR_STATUS_SUCCESS) *out = binding->definition;
        return status;
    }
    if (navigation || background || fog) {
        sulfur_status status;
        if (navigation) {
            definition.has_navigation = true;
            status = x3d_internal_navigation_from_document(conversion,node,&definition.navigation);
        } else if (background) {
            status = x3d_internal_background_from_document(conversion,node,textured_background,&definition.background);
            if (status == SULFUR_STATUS_SUCCESS && textured_background)
                definition.background_texture_bindings = conversion->model->bindings[node->id].background->textures;
        } else {
            definition.has_fog = true;
            definition.local_fog = local_fog;
            status = x3d_internal_fog_from_document(conversion,node,local_fog,&definition.fog);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_definition(scene,&definition,&binding->definition);
        if (status == SULFUR_STATUS_SUCCESS) *out = binding->definition;
        return status;
    }
    definition.visible = x3d_internal_document_boolean(conversion, node, "visible");
    definition.billboard = billboard;
    definition.billboard_axis = x3d_internal_document_vector(conversion,node,"axisOfRotation",(sulfur_vec3f){0,1,0});
    definition.lod = lod;
    if (lod) {
        definition.lod_center = x3d_internal_document_vector(conversion,node,"center",(sulfur_vec3f){0});
        const sulfur_x3d_field *force = sulfur_x3d_find_field(conversion->document,node->id,"forceTransitions");
        definition.force_lod_transitions = force != NULL && force->value.boolean;
        const sulfur_x3d_field *range = sulfur_x3d_find_field(conversion->document,node->id,"range");
        if (range != NULL) {
            for (uint32_t i = 0; i < range->count; ++i) {
                if (!(range->value.numbers[i] > (i == 0 ? 0 : range->value.numbers[i-1]))) {
                    return x3d_internal_invalid_field(conversion,node,"range","LOD ranges must be positive and increasing");
                }
            }
            definition.lod_ranges = range->value.numbers;
            definition.lod_range_count = range->count;
        }
    }
    definition.collision_disabled = collision && !x3d_internal_document_boolean(conversion,node,"enabled");
    if (collision) {
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child);
            child != NULL; child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
            if (child->container_field != NULL && strcmp(child->container_field,"proxy") == 0) definition.collision_has_proxy = true;
        }
    }
    if (viewpoint_group) {
        definition.viewpoint_group = true;
        definition.group_displayed = x3d_internal_document_boolean(conversion,node,"displayed");
        definition.group_center = x3d_internal_document_vector(conversion,node,"center",(sulfur_vec3f){0});
        definition.group_size = x3d_internal_document_vector(conversion,node,"size",(sulfur_vec3f){0});
        if (definition.group_size.x < 0 || definition.group_size.y < 0 || definition.group_size.z < 0) {
            return x3d_internal_invalid_field(conversion,node,"size","Viewpoint group sizes must be nonnegative");
        }
        const sulfur_x3d_field *retain = sulfur_x3d_find_field(conversion->document,node->id,"retainUserOffsets");
        const sulfur_x3d_field *description = sulfur_x3d_find_field(conversion->document,node->id,"description");
        definition.group_retain_camera_offset = retain != NULL && retain->value.boolean;
        if (description != NULL && description->value.strings[0][0] != 0) definition.name = description->value.strings[0];
    }
    if (shape && sulfur_x3d_find_field(conversion->document, node->id, "castShadow") != NULL) {
        if (!x3d_internal_version_four(conversion)) {
            return x3d_internal_invalid_field(conversion, node, "castShadow", "Shape.castShadow requires X3D 4.0");
        }
        definition.exclude_from_shadows = !x3d_internal_document_boolean(conversion, node, "castShadow");
    }
    sulfur_status status = bounds_hint(conversion, node, binding);
    if (status == SULFUR_STATUS_SUCCESS && transform) {
        status = spatial_transform(conversion, node, &definition);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_definition(scene, &definition, &binding->definition);
    }
    if (status == SULFUR_STATUS_SUCCESS && inline_node) {
        const bool four = x3d_internal_version_four(conversion);
        x3d_internal_inspect_fields(conversion, node, four ? "bboxCenter bboxSize bboxDisplay visible url load description global "
            "autoRefresh autoRefreshTimeLimit" : "bboxCenter bboxSize url load");
        x3d_internal_inspect_children(conversion, node);
        if (!four) {
            definition.visible = true;
        } else {
            const sulfur_x3d_field *global = sulfur_x3d_find_field(conversion->document, node->id, "global");
            definition.contain_lights = global == NULL || !global->value.boolean;
            const sulfur_x3d_field *display = sulfur_x3d_find_field(conversion->document, node->id, "bboxDisplay");
            if (display != NULL && display->value.boolean) {
                x3d_internal_unsupported(conversion, node, "bboxDisplay", "Bounding box visualization is unavailable");
            }
            const sulfur_x3d_field *refresh = sulfur_x3d_find_field(conversion->document, node->id, "autoRefresh");
            const sulfur_x3d_field *refresh_limit =
                sulfur_x3d_find_field(conversion->document, node->id, "autoRefreshTimeLimit");
            if (refresh != NULL && refresh->value.numbers[0] < 0) {
                return x3d_internal_invalid_field(conversion, node, "autoRefresh", "Refresh interval must be nonnegative");
            }
            if (refresh_limit != NULL && refresh_limit->value.numbers[0] < 0) {
                return x3d_internal_invalid_field(conversion, node, "autoRefreshTimeLimit", "Refresh time limit must be nonnegative");
            }
        }
        conversion->model->bindings[node->id].inline_node = true;
        ++conversion->model->inline_count;
        status = sulfur_scene_set_definition(scene, binding->definition, &definition);
    } else if (status == SULFUR_STATUS_SUCCESS && shape) {
        status = shape_resources(conversion, node,direct);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        x3d_internal_inspect_fields(conversion, node, humanoid ? "bboxCenter bboxSize bboxDisplay visible center rotation scale scaleOrientation translation name description info loa skeletalConfiguration version jointBindingPositions jointBindingRotations jointBindingScales motionsEnabled" :
            joint ? "bboxCenter bboxSize bboxDisplay visible center rotation scale scaleOrientation translation name description limitOrientation llimit ulimit stiffness skinCoordIndex skinCoordWeight" :
            segment ? "bboxCenter bboxSize bboxDisplay visible name description centerOfMass mass momentsOfInertia" :
            hanim ? "bboxCenter bboxSize bboxDisplay visible center rotation scale scaleOrientation translation name description" :
            transform ? "bboxCenter bboxSize visible center rotation scale scaleOrientation translation" :
            switch_node ? "bboxCenter bboxSize visible whichChoice" :
            collision ? "bboxCenter bboxSize visible enabled" :
            lod ? "bboxCenter bboxSize visible center range forceTransitions level_changed" :
            billboard ? "bboxCenter bboxSize visible axisOfRotation" :
            anchor ? "bboxCenter bboxSize visible url description parameter" :
            viewpoint_group ? "center size description displayed retainUserOffsets" : "bboxCenter bboxSize visible");
        const sulfur_x3d_document *document = conversion->document;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child);
             child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(document, child->next_sibling)) {
            if (x3d_internal_metadata_node(child)) {
                continue;
            }
            const char *child_container = NULL;
            if (humanoid) {
                const char *field = child->container_field != NULL ? child->container_field : "";
                if (x3d_internal_token_in("joints segments sites",field)) {
                    const char *type = strcmp(field,"joints") == 0 ? "HAnimJoint" :
                        strcmp(field,"segments") == 0 ? "HAnimSegment" : "HAnimSite";
                    if (strcmp(child->type,type) != 0 || child->use == NULL) {
                        x3d_internal_conversion_warning(conversion,child,"containerField", "HAnim reference collections require a USE of the matching node type",
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE, false);
                    }
                    continue;
                }
                if (x3d_internal_token_in("skinCoord skinNormal skinBindingCoords skinBindingNormals",field) ||
                    (strcmp(field,"motions") == 0 && strcmp(child->type,"HAnimMotion") == 0)) {
                    continue;
                }
                if (strcmp(child->type,"HAnimDisplacer") == 0 &&
                    (field[0] == '\0' || strcmp(field,"displacers") == 0)) {
                    continue;
                }
                if ((strcmp(field,"skeleton") != 0 || !x3d_internal_token_in("HAnimJoint HAnimSite",child->type)) &&
                    (strcmp(field,"viewpoints") != 0 || strcmp(child->type,"HAnimSite") != 0) && strcmp(field,"skin") != 0) {
                    x3d_internal_unsupported(conversion,child,"containerField","Unsupported HAnimHumanoid child");
                    continue;
                }
                child_container = field;
            } else if (hanim && strcmp(child->type,"HAnimDisplacer") == 0 &&
                (child->container_field == NULL || strcmp(child->container_field,"displacers") == 0)) {
                continue;
            } else if (joint && !x3d_internal_token_in("HAnimJoint HAnimSegment",child->type) &&
                !(strcmp(child->type,"HAnimSite") == 0 && strcmp(sulfur_x3d_get_information(document)->version,"4.1") == 0)) {
                x3d_internal_conversion_warning(conversion,child,"containerField", "HAnimJoint children must be joints or segments",
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE, false);
                continue;
            } else if ((segment || strcmp(node->type,"HAnimSite") == 0) && child->container_field != NULL &&
                strcmp(child->container_field,"coord") == 0 &&
                x3d_internal_token_in("Coordinate CoordinateDouble",child->type)) {
                continue;
            }
            if (viewpoint_group && strcmp(child->type,"ViewpointGroup") != 0 && strcmp(child->type,"Viewpoint") != 0 &&
                strcmp(child->type,"OrthoViewpoint") != 0) {
                x3d_internal_conversion_warning(conversion,child,NULL, "ViewpointGroup accepts only viewpoints and viewpoint groups",
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE, false);
                continue;
            }
            uint32_t child_definition, edge;
            status = x3d_internal_spatial_definition(conversion, child, child_container, depth + 1, &child_definition);
            if (status == SULFUR_STATUS_SUCCESS && child_definition != UINT32_MAX) {
                if (collision && child->container_field != NULL && strcmp(child->container_field,"proxy") == 0) {
                    sulfur_scene_node wrapper = sulfur_scene_node_default();
                    wrapper.collision_proxy = true;
                    wrapper.id = UINT64_MAX - 2;
                    uint32_t proxy_definition;
                    status = sulfur_scene_add_definition(scene,&wrapper,&proxy_definition);
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = sulfur_scene_add_definition_child(scene,proxy_definition,child_definition,&edge);
                        child_definition = proxy_definition;
                    }
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_scene_add_definition_child(scene, binding->definition, child_definition, &edge);
                }
                if (status == SULFUR_STATUS_INVALID_RANGE) {
                    x3d_internal_conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, child, NULL,
                        "Shared hierarchy exceeds Scene depth or occurrence limits");
                }
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = binding->definition;
    }
    return status;
}

sulfur_status x3d_internal_prepare_document(const sulfur_x3d_document *document, struct composition *composition,
    bool root_document,uint32_t dependency_depth,sulfur_x3d_document_diagnostic *diagnostic,sulfur_x3d **out)
{
    if (diagnostic != NULL) {
        *diagnostic = (sulfur_x3d_document_diagnostic){0};
    }
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    const sulfur_x3d_information *info = sulfur_x3d_get_information(document);
    if (info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_x3d *model = calloc(1, sizeof(*model));
    if (model == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    atomic_init(&model->references, 1);
    sulfur_status expansion = x3d_document_expand_prototypes(document,dependency_depth+composition->inherited_depth,
        x3d_internal_resolve_prototype_document,composition,
        diagnostic,&model->expanded_document);
    if (expansion == SULFUR_STATUS_SUCCESS && model->expanded_document != NULL) {
        const sulfur_x3d_information *expanded = sulfur_x3d_get_information(model->expanded_document);
        const uint32_t nodes = expanded->node_count-info->node_count;
        const size_t bytes = expanded->retained_bytes-info->retained_bytes;
        if (nodes > composition->config->composition.max_nodes-composition->nodes ||
            bytes > composition->config->limits.max_retained_bytes-composition->parsed_bytes) {
            expansion = SULFUR_STATUS_INVALID_RANGE;
            x3d_internal_conversion_diagnostic(diagnostic,SULFUR_X3D_DIAGNOSTIC_LIMIT,NULL,NULL,"Expanded prototype composition limit exceeded");
            x3d_internal_diagnostic_source(diagnostic,document);
        } else {
            composition->nodes += nodes;
            composition->parsed_bytes += bytes;
            document = model->expanded_document;
            info = expanded;
        }
    }
    if (expansion != SULFUR_STATUS_SUCCESS) {
        sulfur_x3d_destroy(model);
        return expansion;
    }
    if (info->source != NULL) {
        model->source = strdup(info->source);
        if (model->source == NULL) {
            sulfur_x3d_destroy(model);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (info->title != NULL) {
        model->info.title = strdup(info->title);
        if (model->info.title == NULL) {
            sulfur_x3d_destroy(model);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (info->node_count != 0) {
        model->bindings = calloc(info->node_count, sizeof(*model->bindings));
        if (model->bindings == NULL) {
            sulfur_x3d_destroy(model);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        model->binding_count = info->node_count;
        for (uint32_t i = 0; i < info->node_count; ++i) {
            const sulfur_x3d_node *node = sulfur_x3d_get_node(document, i);
            if (model->expanded_document != NULL && x3d_document_proto_failure(document,i) == NULL) {
                size_t count, omitted;
                const sulfur_x3d_document_diagnostic *attempts = x3d_document_proto_diagnostics(document,i,&count,&omitted);
                for (size_t k = 0; k < count; ++k) x3d_internal_record_diagnostic(model,&attempts[k]);
                model->info.dropped_diagnostic_count += omitted;
            }
            const uint32_t depth = x3d_document_dependency_depth(document,i);
            if (depth > model->external_depth) model->external_depth = depth;
            model->bindings[i].root_definition = UINT32_MAX;
            model->bindings[i].acoustic_source = UINT32_MAX;
            model->bindings[i].published = (sulfur_x3d_binding){
                .source_node = node->use == NULL ? i : node->use_target, .definition = UINT32_MAX,
                .mesh = UINT32_MAX, .appearance = UINT32_MAX, .material = UINT32_MAX, .back_material = UINT32_MAX,
                .coord = UINT32_MAX, .normal = UINT32_MAX, .color = UINT32_MAX, .texcoord = UINT32_MAX, .fog_coord = UINT32_MAX,
                .texture = UINT32_MAX, .image = UINT32_MAX, .texture_transform = UINT32_MAX, .font_style = UINT32_MAX,
                .light = UINT32_MAX};
        }
    }
    struct conversion conversion = {.document = document, .model = model, .diagnostic = diagnostic,
        .composition = composition, .default_material = UINT32_MAX, .angle_unit = 1.0, .length_unit = 1.0};
    for (size_t i = 0; i < info->metadata_count; ++i) {
        const sulfur_x3d_metadata *entry = sulfur_x3d_get_metadata(document, i);
        if (entry->kind == SULFUR_X3D_UNIT) {
            if (strcmp(entry->category, "angle") == 0) conversion.angle_unit = entry->conversion_factor;
            if (strcmp(entry->category, "length") == 0) conversion.length_unit = entry->conversion_factor;
        }
    }
    model->headlight = UINT32_MAX;
    model->initial_navigation = UINT32_MAX;
    model->initial_background = model->initial_fog = UINT32_MAX;
    model->default_view = UINT32_MAX;
    sulfur_status status = sulfur_scene_create(NULL, &model->scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_scene_limits limits = {.max_depth = X3D_SCENE_DEPTH, .max_occurrences = X3D_SCENE_OCCURRENCES};
        status = sulfur_scene_set_limits(model->scene, &limits);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_set_axes(model->scene, (sulfur_scene_axes){
            SULFUR_SCENE_AXIS_NEGATIVE_X, SULFUR_SCENE_AXIS_POSITIVE_Y, SULFUR_SCENE_AXIS_POSITIVE_Z},
            conversion.length_unit);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_prepare_interpolators(&conversion, info->node_count);
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_nurbs_sets(&conversion, info->node_count);
    bool navigation_set = false, headlight = true, extra_headlight = false;
    const sulfur_x3d_node *failed_node = NULL;
    for (const sulfur_x3d_node *node = sulfur_x3d_get_node(document, info->first_node);
         node != NULL && status == SULFUR_STATUS_SUCCESS; node = sulfur_x3d_get_node(document, node->next_sibling)) {
        status = x3d_internal_composition_status(composition);
        if (status != SULFUR_STATUS_SUCCESS) {
            failed_node = node;
            break;
        }
        if (strcmp(node->type, "Shape") == 0 || strcmp(node->type, "Group") == 0 || strcmp(node->type,"Anchor") == 0 ||
            strcmp(node->type, "Transform") == 0 || strcmp(node->type, "Switch") == 0 || strcmp(node->type, "Viewpoint") == 0 || strcmp(node->type, "OrthoViewpoint") == 0 ||
            strcmp(node->type, "NurbsSet") == 0 || strcmp(node->type, "ViewpointGroup") == 0 ||
            strcmp(node->type, "Inline") == 0 || strcmp(node->type, "LOD") == 0 || strcmp(node->type, "Billboard") == 0 ||
            strcmp(node->type, "Collision") == 0 || strcmp(node->type,"NavigationInfo") == 0 ||
            strcmp(node->type,"Background") == 0 || strcmp(node->type,"TextureBackground") == 0 ||
            strcmp(node->type,"Fog") == 0 || strcmp(node->type,"LocalFog") == 0 || strcmp(node->type,"TimeSensor") == 0 ||
            x3d_internal_audio_group_node(node->type) || x3d_internal_audio_source_node(node->type) ||
            x3d_internal_hanim_transform(node->type) || strcmp(node->type,"HAnimSegment") == 0 ||
            x3d_internal_interpolator_type(node->type) != NULL || x3d_internal_sensor_kind(node->type) != SENSOR_NONE ||
            x3d_internal_event_utility(node->type) || x3d_internal_metadata_node(node) || strcmp(node->type,"WorldInfo") == 0 ||
            x3d_internal_authored_light_type(node) != SULFUR_LIGHT_UNSUPPORTED) {
            uint32_t *definition = &model->bindings[node->id].root_definition;
            status = x3d_internal_spatial_definition(&conversion,node,NULL,1,definition);
            if (status == SULFUR_STATUS_SUCCESS && *definition != UINT32_MAX && x3d_document_behavior_node(document,node->id)) {
                sulfur_scene_node hidden = *sulfur_scene_get_definition(model->scene,*definition);
                hidden.visible = false;
                status = sulfur_scene_set_definition(model->scene,*definition,&hidden);
            }
            if (status == SULFUR_STATUS_SUCCESS && strcmp(node->type,"NavigationInfo") == 0 && *definition != UINT32_MAX) {
                const bool enabled = sulfur_scene_get_definition(model->scene,*definition)->navigation.headlight;
                if (!navigation_set) headlight = enabled;
                else extra_headlight |= enabled;
                navigation_set = true;
            }
        } else if (x3d_internal_token_in("ROUTE IMPORT EXPORT ProtoDeclare ExternProtoDeclare HAnimMotion RigidBodyCollection",node->type) ||
            x3d_internal_resolved_node(&conversion,node,"children",false) == NULL) {
            continue;
        } else {
            x3d_internal_unsupported(&conversion, node, NULL, "Node is outside primitive conversion");
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            failed_node = node;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && root_document && model->description_count == 0) {
        status = x3d_internal_viewpoint_from_document(&conversion, NULL, &model->default_view);
    }
    for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < info->node_count; ++i) {
        const uint32_t primary = x3d_document_proto_root(document,i);
        if (primary != UINT32_MAX) model->bindings[i].published.definition = model->bindings[primary].published.definition;
    }
    model->default_headlight = root_document && (headlight || extra_headlight);
    for (uint32_t i = 0; i < conversion.material_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        uint32_t index;
        status = sulfur_scene_add_material(model->scene, &conversion.materials[i], composition->images, composition->image_count, &index);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = publish_resources(&conversion);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = x3d_internal_hanim_meshes(&conversion);
    }
    free(conversion.materials);
    if (model->diagnostic_allocation_failed) status = SULFUR_STATUS_ALLOCATION_FAILED;
    if (status != SULFUR_STATUS_SUCCESS) {
        if (diagnostic != NULL && diagnostic->kind == SULFUR_X3D_DIAGNOSTIC_NONE) {
            x3d_internal_conversion_diagnostic(diagnostic, SULFUR_X3D_DIAGNOSTIC_CONVERSION, failed_node, NULL, sulfur_status_string(status));
        }
        if (diagnostic != NULL && diagnostic->source[0] == '\0') x3d_internal_diagnostic_source_at(diagnostic, document, failed_node);
        sulfur_x3d_destroy(model);
        return status;
    }
    model->asset = sulfur_scene_get_asset(model->scene);
    *out = model;
    return SULFUR_STATUS_SUCCESS;
}
