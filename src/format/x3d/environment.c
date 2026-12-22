#define _GNU_SOURCE
#include "x3d_internal.h"

#include "src/scene/scene_internal.h"

sulfur_status x3d_internal_navigation_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_scene_navigation *out)
{
    x3d_internal_inspect_fields(conversion,node,"type speed avatarSize visibilityLimit headlight transitionType transitionTime");
    x3d_internal_inspect_children(conversion,node);
    sulfur_scene_navigation navigation = sulfur_scene_navigation_default();
    navigation.headlight = x3d_internal_document_boolean(conversion,node,"headlight");
    navigation.speed = x3d_internal_document_number(conversion,node,"speed",1);
    navigation.visibility_limit = x3d_internal_document_number(conversion,node,"visibilityLimit",0);
    navigation.transition_time = x3d_internal_document_number(conversion,node,"transitionTime",1);
    if (!isfinite(navigation.speed) || navigation.speed < 0) {
        return x3d_internal_invalid_field(conversion,node,"speed","Navigation speed must be finite and nonnegative");
    }
    if (!isfinite(navigation.visibility_limit) || navigation.visibility_limit < 0) {
        return x3d_internal_invalid_field(conversion,node,"visibilityLimit","Visibility limit must be finite and nonnegative");
    }
    if (!isfinite(navigation.transition_time) || navigation.transition_time < 0) {
        return x3d_internal_invalid_field(conversion,node,"transitionTime","Transition time must be finite and nonnegative");
    }
    const sulfur_x3d_field *size = sulfur_x3d_find_field(conversion->document,node->id,"avatarSize");
    if (size != NULL) {
        double *dimensions[] = {&navigation.radius,&navigation.eye_height,&navigation.step_height};
        for (uint32_t i = 0; i < size->count && i < 3; ++i) {
            if (!isfinite(size->value.numbers[i]) || size->value.numbers[i] < 0) {
                return x3d_internal_invalid_field(conversion,node,"avatarSize","Avatar sizes must be finite and nonnegative");
            }
            *dimensions[i] = size->value.numbers[i];
        }
    }
    const sulfur_x3d_field *modes = sulfur_x3d_find_field(conversion->document,node->id,"type");
    if (modes != NULL) {
        static const char *const names[] = {"EXAMINE","WALK","FLY","LOOKAT","NONE","ANY"};
        navigation.mode_count = 0;
        uint32_t seen = 0;
        for (uint32_t i = 0; i < modes->count; ++i) {
            unsigned j = 0;
            while (j < SULFUR_SCENE_NAV_MODE_COUNT && strcmp(modes->value.strings[i],names[j]) != 0) ++j;
            if (j == SULFUR_SCENE_NAV_MODE_COUNT) {
                x3d_internal_unsupported(conversion,node,"type","Unimplemented navigation mode");
            } else if ((seen & (1U << j)) == 0) {
                seen |= 1U << j;
                navigation.modes[navigation.mode_count++] = (sulfur_scene_navigation_mode)j;
            }
        }
        if (navigation.mode_count == 0) {
            navigation.modes[0] = SULFUR_SCENE_NAV_NONE;
            navigation.mode_count = 1;
        }
    }
    const sulfur_x3d_field *transition = sulfur_x3d_find_field(conversion->document,node->id,"transitionType");
    for (uint32_t i = 0; transition != NULL && i < transition->count; ++i) {
        const char *type = transition->value.strings[i];
        if (strcmp(type,"TELEPORT") == 0) navigation.transition = SULFUR_SCENE_CAMERA_TELEPORT;
        else if (strcmp(type,"LINEAR") == 0) navigation.transition = SULFUR_SCENE_CAMERA_LINEAR;
        else if (strcmp(type,"ANIMATE") == 0) navigation.transition = SULFUR_SCENE_CAMERA_SMOOTH;
        else {
            x3d_internal_unsupported(conversion,node,"transitionType","Unimplemented camera transition");
            continue;
        }
        break;
    }
    *out = navigation;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_background_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    bool textured, const sulfur_scene_environment **out)
{
    x3d_internal_inspect_fields(conversion,node,textured ? "skyColor skyAngle groundColor groundAngle transparency" :
        "skyColor skyAngle groundColor groundAngle transparency frontUrl backUrl leftUrl rightUrl topUrl bottomUrl");
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_field *colors[] = {sulfur_x3d_find_field(document,node->id,"skyColor"),
        sulfur_x3d_find_field(document,node->id,"groundColor")};
    const sulfur_x3d_field *angles[] = {sulfur_x3d_find_field(document,node->id,"skyAngle"),
        sulfur_x3d_find_field(document,node->id,"groundAngle")};
    const uint32_t count[] = {colors[0] != NULL ? colors[0]->count : 1, colors[1] != NULL ? colors[1]->count : 0};
    for (unsigned i = 0; i < 2; ++i) {
        const uint32_t angle_count = angles[i] != NULL ? angles[i]->count : 0;
        if ((count[i] == 0 ? angle_count != 0 : angle_count + 1 != count[i]) || count[i] > 1024) {
            return x3d_internal_invalid_field(conversion,node,i == 0 ? "skyColor" : "groundColor",
                "Each gradient must provide one color beyond its angle count");
        }
    }
    struct x3d_background *background = calloc(1,sizeof(*background));
    if (background == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    conversion->model->bindings[node->id].background = background;
    background->stops = calloc(count[0]+count[1]+1,sizeof(*background->stops));
    if (background->stops == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    background->backdrop = (sulfur_environment_backdrop){.sky = background->stops, .sky_count = count[0],
        .ground = background->stops+count[0], .ground_count = count[1],
        .transparency = x3d_internal_document_number(conversion,node,"transparency",0)};
    for (unsigned i = 0; i < 2; ++i) {
        sulfur_environment_color_stop *stops = background->stops + (i == 0 ? 0 : count[0]);
        for (uint32_t j = 0; j < count[i]; ++j) {
            if (colors[i] != NULL) {
                const double *rgb = colors[i]->value.numbers + 3*j;
                stops[j].color = (sulfur_vec3f){(float)rgb[0],(float)rgb[1],(float)rgb[2]};
                if (!sulfur_appearance_color_valid(stops[j].color) || rgb[0] > 1 || rgb[1] > 1 || rgb[2] > 1) {
                    return x3d_internal_invalid_field(conversion,node,i == 0 ? "skyColor" : "groundColor","Colors must be in [0,1]");
                }
            }
            if (j != 0) {
                stops[j].angle = (float)(angles[i]->value.numbers[j-1]*conversion->angle_unit);
                if (stops[j].angle < stops[j-1].angle || stops[j].angle > (i == 0 ? SULFUR_MATH_PI_F32 : SULFUR_MATH_PI_F32*.5f)) {
                    return x3d_internal_invalid_field(conversion,node,i == 0 ? "skyAngle" : "groundAngle",
                        "Gradient angles must be nondecreasing and within the sphere or hemisphere");
                }
            }
        }
    }
    const char *const url_names[] = {"rightUrl","leftUrl","topUrl","bottomUrl","backUrl","frontUrl"};
    const char *const texture_names[] = {"rightTexture","leftTexture","topTexture","bottomTexture","backTexture","frontTexture"};
    const struct composition *composition = conversion->composition;
    unsigned face_size = 128;
    if (!textured) {
        for (unsigned i = 0; i < SULFUR_ENVIRONMENT_FACE_COUNT; ++i) {
            struct x3d_binding image = {.texture = sulfur_mesh_map_default()};
            const sulfur_status status = x3d_internal_resolve_texture_image(conversion,node,sulfur_x3d_find_field(document,node->id,url_names[i]),
                false,true,&image);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (image.texture.enabled) background->backdrop.faces[i] = composition->images[image.texture.image].image;
        }
    }
    unsigned seen = 0;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document,node->first_child); child != NULL;
        child = sulfur_x3d_get_node(document,child->next_sibling)) {
        if (strncmp(child->type,"Metadata",8) == 0) continue;
        unsigned face = 0;
        while (face < SULFUR_ENVIRONMENT_FACE_COUNT && (child->container_field == NULL ||
            strcmp(child->container_field,texture_names[face]) != 0)) ++face;
        if (!textured || face == SULFUR_ENVIRONMENT_FACE_COUNT ||
            (strcmp(child->type,"ImageTexture") != 0 && strcmp(child->type,"PixelTexture") != 0)) {
            x3d_internal_unsupported(conversion,child,NULL,"Unsupported background child or texture source");
            continue;
        }
        if (seen & (1U << face)) return x3d_internal_invalid_field(conversion,child,"containerField","Expected one texture per face");
        seen |= 1U << face;
        const sulfur_x3d_node *texture = x3d_internal_resolved_node(conversion,child,texture_names[face],true);
        const sulfur_status status = x3d_internal_resolve_texture(conversion,texture,true);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const struct x3d_binding *binding = &conversion->model->bindings[texture->id];
        background->textures[face] = binding->texture.texture;
        if (binding->texture.enabled) {
            background->backdrop.faces[face] = composition->images[binding->texture.image].image;
            if (strcmp(texture->type,"PixelTexture") == 0) background->backdrop.nearest_faces |= 1U << face;
        }
    }
    for (unsigned i = 0; i < SULFUR_ENVIRONMENT_FACE_COUNT; ++i) {
        sulfur_image_information info;
        if (background->backdrop.faces[i] != NULL &&
            sulfur_image_get_information(background->backdrop.faces[i],&info) == SULFUR_STATUS_SUCCESS) {
            const unsigned extent = info.width > info.height ? info.width : info.height;
            while (face_size < extent && face_size < 512) face_size *= 2;
        }
    }
    background->source = (sulfur_environment_source){.type = SULFUR_ENVIRONMENT_BACKDROP, .backdrop = &background->backdrop};
    if (sulfur_environment_source_validate(&background->source) != SULFUR_STATUS_SUCCESS) {
        return x3d_internal_invalid_field(conversion,node,"transparency","Transparency must be in [0,1]");
    }
    background->environment = sulfur_scene_environment_default(&background->source);
    background->environment.settings.background_transparency = background->backdrop.transparency;
    background->backdrop.transparency = 0;
    background->environment.quality.face_size = face_size;
    *out = &background->environment;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_fog_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    bool local, sulfur_fog *out)
{
    x3d_internal_inspect_fields(conversion,node,local ? "color fogType visibilityRange enabled" : "color fogType visibilityRange");
    x3d_internal_inspect_children(conversion,node);
    *out = (sulfur_fog){.color = x3d_internal_document_vector(conversion,node,"color",(sulfur_vec3f){1,1,1}),
        .visibility_range = x3d_internal_document_number(conversion,node,"visibilityRange",0),
        .enabled = !local || x3d_internal_document_boolean(conversion,node,"enabled")};
    const sulfur_x3d_field *mode = sulfur_x3d_find_field(conversion->document,node->id,"fogType");
    if (mode != NULL) {
        if (strcmp(mode->value.strings[0],"EXPONENTIAL") == 0) out->mode = SULFUR_FOG_EXPONENTIAL;
        else if (strcmp(mode->value.strings[0],"LINEAR") != 0) {
            return x3d_internal_invalid_field(conversion,node,"fogType","Expected LINEAR or EXPONENTIAL");
        }
    }
    if (!sulfur_fog_valid(out) || out->color.x > 1 || out->color.y > 1 || out->color.z > 1) {
        return x3d_internal_invalid_field(conversion,node,"visibilityRange","Fog range and color must be within their stated limits");
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_viewpoint_from_document(struct conversion *conversion, const sulfur_x3d_node *node,
    uint32_t *definition)
{
    sulfur_x3d *model = conversion->model;
    sulfur_scene_node occurrence = sulfur_scene_node_default();
    sulfur_scene_camera camera = {.forward = {0, 0, -1}, .up = {0, 1, 0}, .minimum_fov = true,
        .vertical_fov = SULFUR_MATH_PI_F32 / 4, .near_plane = .1f, .far_plane = 1000,
        .automatic_near = true, .automatic_far = true};
    camera.frame_on_bind = node == NULL && conversion->composition->config->frame_default_viewpoint;
    const char *description = node == NULL ? "Default Viewpoint" : "Viewpoint";
    uint32_t navigation_definition = UINT32_MAX;
    occurrence.rest.translation = (sulfur_vec3f){0, 0, 10};
    occurrence.id = node == NULL ? UINT64_MAX : node->id;
    if (node != NULL) {
        x3d_internal_inspect_fields(conversion, node, "position orientation fieldOfView description centerOfRotation jump retainUserOffsets "
            "nearDistance farDistance viewAll");
        const float near_distance = x3d_internal_document_number(conversion,node,"nearDistance",-1);
        const float far_distance = x3d_internal_document_number(conversion,node,"farDistance",-1);
        if (!(near_distance == -1 || (isfinite(near_distance) && near_distance > 0))) {
            return x3d_internal_invalid_field(conversion,node,"nearDistance","Expected -1 or a positive distance");
        }
        if (!(far_distance == -1 || (isfinite(far_distance) && far_distance > 0)) ||
            (near_distance > 0 && far_distance > 0 && near_distance >= far_distance)) {
            return x3d_internal_invalid_field(conversion,node,"farDistance","Expected -1 or a distance beyond the near plane");
        }
        camera.automatic_near = near_distance == -1;
        camera.automatic_far = far_distance == -1;
        camera.near_plane = near_distance > 0 ? near_distance : far_distance > 0 ? fminf(.1f,far_distance/10) : .1f;
        camera.far_plane = far_distance > 0 ? far_distance : fmaxf(1000,camera.near_plane*2);
        const sulfur_vec3f center = x3d_internal_document_vector(conversion,node,"centerOfRotation",(sulfur_vec3f){0});
        camera.center_of_rotation = (sulfur_vec3d){center.x,center.y,center.z};
        camera.keep_camera_pose = !x3d_internal_document_boolean(conversion,node,"jump");
        const sulfur_x3d_field *retain = sulfur_x3d_find_field(conversion->document,node->id,"retainUserOffsets");
        const sulfur_x3d_field *frame = sulfur_x3d_find_field(conversion->document,node->id,"viewAll");
        camera.retain_camera_offset = retain != NULL && retain->value.boolean;
        camera.frame_on_bind = frame != NULL && frame->value.boolean;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child);
            child != NULL; child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
            if (x3d_internal_version_four(conversion) && strcmp(child->type,"NavigationInfo") == 0 &&
                !camera.has_navigation) {
                if (child->container_field != NULL && strcmp(child->container_field,"navigationInfo") != 0) {
                    x3d_internal_conversion_warning(conversion,child,"containerField", "Expected navigationInfo on the viewpoint",
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE, false);
                    continue;
                }
                const sulfur_status status = x3d_internal_spatial_definition(conversion,child,NULL,1,&navigation_definition);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                const sulfur_scene_node *definition = sulfur_scene_get_definition(model->scene,navigation_definition);
                if (definition != NULL) {
                    camera.navigation = definition->navigation;
                    camera.has_navigation = true;
                }
            } else if (strncmp(child->type,"Metadata",8) != 0) {
                x3d_internal_unsupported(conversion,child,NULL,"Unsupported viewpoint child");
            }
        }
        const sulfur_x3d_field *fov = sulfur_x3d_find_field(conversion->document, node->id, "fieldOfView");
        occurrence.rest.translation = x3d_internal_document_vector(conversion, node, "position", occurrence.rest.translation);
        const sulfur_x3d_field *rotation_field = sulfur_x3d_find_field(conversion->document, node->id, "orientation");
        if (rotation_field != NULL) {
            const double *axis_angle = rotation_field->value.numbers;
            const sulfur_vec3f axis = {(float)axis_angle[0], (float)axis_angle[1], (float)axis_angle[2]};
            if (axis_angle[3] != 0 && sulfur_quatf_from_axis_angle(axis, (float)(axis_angle[3] * conversion->angle_unit),
                &occurrence.rest.rotation) != SULFUR_STATUS_SUCCESS) {
                return x3d_internal_invalid_field(conversion, node, "orientation", "A nonzero rotation requires a nonzero axis");
            }
        }
        if (strcmp(node->type, "OrthoViewpoint") == 0) {
            static const double default_bounds[] = {-1, -1, 1, 1};
            if (fov != NULL && fov->count != 4) {
                return x3d_internal_invalid_field(conversion, node, "fieldOfView", "Orthographic field of view requires four bounds");
            }
            const double *bounds = fov != NULL ? fov->value.numbers : default_bounds;
            camera.orthographic = true;
            camera.orthographic_size = (sulfur_vec2f){(float)(bounds[2] - bounds[0]), (float)(bounds[3] - bounds[1])};
            camera.orthographic_center = (sulfur_vec2f){(float)(bounds[0] * .5 + bounds[2] * .5),
                (float)(bounds[1] * .5 + bounds[3] * .5)};
            if (!(camera.orthographic_size.x > 0 && camera.orthographic_size.y > 0) ||
                !isfinite(camera.orthographic_size.x) || !isfinite(camera.orthographic_size.y)) {
                return x3d_internal_invalid_field(conversion, node, "fieldOfView", "Orthographic bounds must be finite and increasing");
            }
        } else {
            if (fov != NULL) camera.vertical_fov = (float)(fov->value.numbers[0] * conversion->angle_unit);
            if (!(camera.vertical_fov > 0 && camera.vertical_fov < SULFUR_MATH_PI_F32)) {
                return x3d_internal_invalid_field(conversion, node, "fieldOfView", "Field of view must be between zero and pi");
            }
        }
        const sulfur_x3d_field *text = sulfur_x3d_find_field(conversion->document, node->id, "description");
        if (text != NULL && text->value.strings[0][0] != '\0') {
            description = text->value.strings[0];
        }
    }
    sulfur_status status = sulfur_transform_from_quat_f32(occurrence.rest.rotation, &occurrence.local);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    occurrence.local = sulfur_mat4f_multiply(sulfur_transform_translation_f32(occurrence.rest.translation), occurrence.local);

    uint32_t count = model->description_count;
    struct x3d_viewpoint *viewpoints = x3d_internal_grow(model->viewpoints, count, &model->viewpoint_capacity, sizeof(*viewpoints));
    if (viewpoints == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    model->viewpoints = viewpoints;
    viewpoints[count].description = strdup(description);
    if (viewpoints[count].description == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    ++model->description_count;
    camera.name = viewpoints[count].description;
    occurrence.name = camera.name;
    status = sulfur_scene_add_camera(model->scene, &camera, &occurrence.camera);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_add_definition(model->scene, &occurrence, definition);
    }
    if (status == SULFUR_STATUS_SUCCESS && navigation_definition != UINT32_MAX) {
        uint32_t edge;
        status = sulfur_scene_add_definition_child(model->scene,*definition,navigation_definition,&edge);
    }
    return status;
}

sulfur_status x3d_internal_update_route_atmosphere(sulfur_x3d_runtime *runtime,uint32_t index,
    const char *name,const struct x3d_event_value *payload)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    const double *value = payload->count <= 4 ? payload->scalar : payload->values;
    const size_t count = payload->count;
    if (node->kind == ROUTE_BACKGROUND) {
        if (strcmp(name,"transparency") == 0)
            return sulfur_scene_instance_set_definition_background_transparency(runtime->instance,node->definition,(float)value[0]);
        const sulfur_environment_backdrop *backdrop = sulfur_scene_instance_definition_backdrop(runtime->instance,node->definition);
        if (backdrop == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        const bool ground = strncmp(name,"ground",6) == 0;
        const bool colors = x3d_internal_token_in("skyColor groundColor",name);
        const uint32_t stops_count = ground ? backdrop->ground_count : backdrop->sky_count;
        const sulfur_environment_color_stop *previous = ground ? backdrop->ground : backdrop->sky;
        const size_t angles = stops_count != 0 ? stops_count-1 : 0;
        const size_t received = count / 3;
        const bool surplus = colors && count % 3 == 0 && stops_count > 1 && received > stops_count;
        if ((colors && (count % 3 != 0 || (!surplus && count != (size_t)stops_count*3 && (stops_count > 1 || count > 3)))) ||
            (!colors && count != angles)) {
            char message[120];
            if (colors) snprintf(message,sizeof(message),"Received %zu colors for %zu angles. Expected %zu colors.",
                count/3,angles,angles+1);
            else snprintf(message,sizeof(message),"Received %zu angles for %u colors. Expected %zu angles.",count,
                stops_count,angles);
            x3d_internal_runtime_diagnostic(runtime,index,SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,name,NULL,message);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        const uint32_t total = colors ? (uint32_t)(surplus ? stops_count : count/3) : stops_count;
        sulfur_environment_color_stop stops[1024];
        if (total > sizeof(stops)/sizeof(*stops)) return SULFUR_STATUS_INVALID_RANGE;
        for (uint32_t i = 0; i < total; ++i) {
            stops[i] = i < stops_count ? previous[i] : (sulfur_environment_color_stop){0};
            if (colors) {
                const double *rgb = value + 3*i;
                if (rgb[0] < 0 || rgb[0] > 1 || rgb[1] < 0 || rgb[1] > 1 || rgb[2] < 0 || rgb[2] > 1)
                    return SULFUR_STATUS_INVALID_RANGE;
                stops[i].color = (sulfur_vec3f){(float)rgb[0],(float)rgb[1],(float)rgb[2]};
            } else if (i != 0) {
                stops[i].angle = (float)(value[i-1]*node->angle_unit);
            }
        }
        return sulfur_scene_instance_set_definition_gradient(runtime->instance,node->definition,ground,stops,total);
    }
    if (node->kind == ROUTE_FOG) {
        sulfur_fog fog = state->fog;
        if (strcmp(name,"visibilityRange") == 0) fog.visibility_range = (float)value[0];
        else if (strcmp(name,"enabled") == 0) fog.enabled = value[0] != 0;
        else if (strcmp(name,"fogType") == 0) {
            if (payload->text == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
            if (strcmp(payload->text,"LINEAR") == 0) fog.mode = SULFUR_FOG_LINEAR;
            else if (strcmp(payload->text,"EXPONENTIAL") == 0) fog.mode = SULFUR_FOG_EXPONENTIAL;
            else return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        else fog.color = (sulfur_vec3f){(float)value[0],(float)value[1],(float)value[2]};
        const sulfur_status status = sulfur_scene_instance_set_definition_fog(runtime->instance,node->definition,&fog);
        if (status == SULFUR_STATUS_SUCCESS) state->fog = fog;
        return status;
    }
    sulfur_scene_navigation nav = state->navigation;
    if (strcmp(name,"headlight") == 0) nav.headlight = value[0] != 0;
    else if (strcmp(name,"speed") == 0) nav.speed = value[0];
    else if (strcmp(name,"visibilityLimit") == 0) nav.visibility_limit = value[0];
    else if (strcmp(name,"transitionTime") == 0) nav.transition_time = value[0];
    else {
        if (count != 3) return SULFUR_STATUS_INVALID_ARGUMENT;
        nav.radius = value[0];
        nav.eye_height = value[1];
        nav.step_height = value[2];
    }
    const sulfur_status status = sulfur_scene_instance_set_definition_navigation(runtime->instance,node->definition,&nav);
    if (status == SULFUR_STATUS_SUCCESS) state->navigation = nav;
    return status;
}

uint32_t x3d_internal_runtime_viewpoint(const sulfur_x3d_runtime *runtime)
{
    uint32_t occurrence = sulfur_scene_instance_binding(runtime->instance,SULFUR_SCENE_BIND_VIEWPOINT).occurrence;
    if (occurrence == UINT32_MAX) {
        (void)sulfur_x3d_get_viewpoint(runtime->root->model,runtime->root->model->info.initial_viewpoint,&occurrence);
    }
    return occurrence;
}

sulfur_status sulfur_x3d_get_viewpoint(const sulfur_x3d *model, uint32_t index, uint32_t *occurrence)
{
    if (model == NULL || index >= model->info.viewpoint_count || occurrence == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *occurrence = model->viewpoint_occurrences[index];
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_x3d_update_view(const sulfur_x3d *model, sulfur_scene_instance *instance, uint32_t index,
    float aspect)
{
    uint32_t occurrence;
    if (instance == NULL || model == NULL || sulfur_scene_instance_get_source_asset(instance) != model->asset ||
        sulfur_x3d_get_viewpoint(model,index,&occurrence) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_status status = sulfur_scene_instance_update(instance);
    sulfur_scene_camera_pose pose;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_camera_pose(instance,occurrence,aspect,&pose);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_evaluate_camera(instance,&pose);
    if (status != SULFUR_STATUS_SUCCESS || model->headlight == UINT32_MAX) return status;
    const sulfur_scene_light *previous;
    status = sulfur_scene_instance_get_occurrence_light_description(instance,model->headlight,&previous);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (previous == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_scene_light light = *previous;
    light.enabled = sulfur_scene_instance_navigation(instance,occurrence).headlight;
    sulfur_mat4d world, inverse;
    sulfur_vec3d direction;
    status = sulfur_scene_instance_get_world_f64(instance,occurrence,&world,NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_inverse_f64(world,&inverse);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_quatd_rotate_vec3(pose.orientation,(sulfur_vec3d){0,0,-1},&direction);
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    direction = sulfur_transform_direction_f64(inverse,direction);
    light.direction = (sulfur_vec3f){(float)direction.x,(float)direction.y,(float)direction.z};
    if (light.enabled != previous->enabled || light.direction.x != previous->direction.x ||
        light.direction.y != previous->direction.y || light.direction.z != previous->direction.z) {
        status = sulfur_scene_instance_set_occurrence_light(instance,model->headlight,&light);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_set_parent(instance,model->headlight,occurrence);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_scene_instance_update(instance) : status;
}

static sulfur_status select_viewpoint(const sulfur_x3d *model, sulfur_scene_instance *instance, uint32_t index,
    float aspect, double time, bool animate)
{
    uint32_t occurrence;
    if (instance == NULL || model == NULL || sulfur_scene_instance_get_source_asset(instance) != model->asset ||
        sulfur_x3d_get_viewpoint(model,index,&occurrence) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_navigation navigation = sulfur_scene_instance_navigation(instance,occurrence);
    const sulfur_status status = sulfur_scene_instance_bind_viewpoint(instance,occurrence,aspect,
        animate ? navigation.transition : SULFUR_SCENE_CAMERA_TELEPORT,time,navigation.transition_time);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_x3d_update_view(model,instance,index,aspect) : status;
}

sulfur_status sulfur_x3d_select_viewpoint(const sulfur_x3d *model, sulfur_scene_instance *instance, uint32_t index)
{
    return select_viewpoint(model,instance,index,1,0,false);
}

sulfur_status sulfur_x3d_select_viewpoint_at(const sulfur_x3d *model, sulfur_scene_instance *instance,
    uint32_t index, float aspect, double time)
{
    return select_viewpoint(model,instance,index,aspect,time,true);
}
