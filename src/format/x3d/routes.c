#define _GNU_SOURCE
#include "x3d_internal.h"

struct prepare_script_cascade {
    sulfur_x3d_runtime *runtime;
    double time;
    bool pending;
};

void x3d_internal_routes_destroy(sulfur_x3d *model)
{
    for (uint32_t i = 0; i < model->route_count; ++i) {
        const sulfur_x3d_route_information *info = &model->routes[i].info;
        free((void *)info->from_node);
        free((void *)info->from_field);
        free((void *)info->to_node);
        free((void *)info->to_field);
    }
    for (uint32_t i = 0; i < model->node_count; ++i) {
        free(model->route_nodes[i].targets);
        free(model->route_nodes[i].sequence[0]);
        free(model->route_nodes[i].sequence[1]);
        free(model->route_nodes[i].morph_channels);
        free(model->route_nodes[i].target_deformations);
        free(model->route_nodes[i].displacer_indices);
        free(model->route_nodes[i].displacements);
        x3d_internal_release_motion(model->route_nodes[i].motion);
        free(model->route_nodes[i].target_meshes);
        free(model->route_nodes[i].node_type);
        x3d_internal_release_script_sources(model->route_nodes[i].script_source);
        free(model->route_nodes[i].sensor);
        free(model->route_nodes[i].inline_urls);
        free(model->route_nodes[i].inline_source);
        free(model->route_nodes[i].inline_ancestors);
    }
    free(model->route_nodes);
    for (uint32_t i = 0; i < model->motion_count; ++i) {
        struct x3d_motion_association *motion = &model->motions[i];
        for (uint32_t j = 0; j < motion->joint_count; ++j) free(motion->joints[j].name);
        free(motion->joints);
    }
    free(model->motions);
    for (uint32_t i = 0; i < model->name_count; ++i) {
        free((void *)model->names[i].info.name);
        free((void *)model->names[i].info.node_name);
        free((void *)model->names[i].info.inline_name);
    }
    free(model->names);
    free(model->proto_routes);
    free(model->scope_inlines);
    free(model->definition_refs);
    free(model->route_fields);
    free(model->routes);
}

bool x3d_internal_grouping_node(const char *name)
{
    return x3d_internal_token_in("Group Transform Switch LOD Billboard Collision Anchor HAnimJoint HAnimSegment HAnimSite",name);
}

enum x3d_route_node_kind x3d_internal_route_node_kind(const sulfur_x3d_node *node)
{
    const char *name = node->type;
    if (x3d_internal_interpolator_type(name) != NULL) return ROUTE_INTERPOLATOR;
    if (x3d_internal_authored_light_type(node) != SULFUR_LIGHT_UNSUPPORTED) return ROUTE_LIGHT;
    if (strcmp(name,"TimeSensor") == 0) return ROUTE_TIMER;
    if (strcmp(name,"AcousticProperties") == 0) return ROUTE_ACOUSTIC;
    if (x3d_internal_audio_source_node(name)) return ROUTE_AUDIO_CLIP;
    if (x3d_internal_audio_processor_kind(name) != 0) return ROUTE_AUDIO_PROCESSOR;
    if (x3d_internal_audio_group_node(name)) return ROUTE_SOUND;
    if (x3d_internal_sensor_kind(name) != SENSOR_NONE) return ROUTE_SENSOR;
    if (strcmp(name,"BooleanFilter") == 0) return ROUTE_BOOLEAN_FILTER;
    if (strcmp(name,"BooleanToggle") == 0) return ROUTE_BOOLEAN_TOGGLE;
    if (strcmp(name,"TimeTrigger") == 0) return ROUTE_TIME_TRIGGER;
    if (strcmp(name,"BooleanTrigger") == 0) return ROUTE_BOOLEAN_TRIGGER;
    if (strcmp(name,"IntegerTrigger") == 0) return ROUTE_INTEGER_TRIGGER;
    if (strcmp(name,"IntegerSequencer") == 0) return ROUTE_INTEGER_SEQUENCE;
    if (strcmp(name,"Transform") == 0 || x3d_internal_hanim_transform(name)) return ROUTE_TRANSFORM;
    if (strcmp(name,"Material") == 0 || strcmp(name,"PhysicalMaterial") == 0 || strcmp(name,"UnlitMaterial") == 0)
        return ROUTE_MATERIAL;
    if (strcmp(name,"TextureTransform") == 0) return ROUTE_TEXTURE;
    if (strcmp(name,"ImageTexture") == 0) return ROUTE_IMAGE;
    if (strcmp(name,"Viewpoint") == 0 || strcmp(name,"OrthoViewpoint") == 0) return ROUTE_VIEW;
    if (strcmp(name,"NavigationInfo") == 0) return ROUTE_NAVIGATION;
    if (strcmp(name,"Background") == 0 || strcmp(name,"TextureBackground") == 0) return ROUTE_BACKGROUND;
    if (strcmp(name,"Fog") == 0 || strcmp(name,"LocalFog") == 0) return ROUTE_FOG;
    if (strcmp(name,"Switch") == 0) return ROUTE_SWITCH;
    if (x3d_internal_token_in("Coordinate CoordinateDouble",name)) return ROUTE_COORDINATE;
    if (strcmp(name,"Normal") == 0) return ROUTE_NORMAL;
    if (strcmp(name,"Inline") == 0) return ROUTE_INLINE;
    if (strcmp(name,"ProtoInstance") == 0) return ROUTE_PROTOTYPE;
    if (strcmp(name,"Script") == 0) return ROUTE_SCRIPT;
    if (strcmp(name,"HAnimDisplacer") == 0) return ROUTE_DISPLACER;
    if (strcmp(name,"HAnimMotion") == 0) return ROUTE_MOTION;
    if (strcmp(name,"Extrusion") == 0) return ROUTE_EXTRUSION;
    if (strcmp(name,"ElevationGrid") == 0) return ROUTE_ELEVATION;
    if (strcmp(name,"Text") == 0) return ROUTE_TEXT;
    if (x3d_internal_token_in("IndexedFaceSet IndexedLineSet IndexedTriangleFanSet IndexedTriangleStripSet",name)) return ROUTE_INDEX;
    if (x3d_internal_grouping_node(name)) return ROUTE_GROUP;
    return ROUTE_NONE;
}

bool x3d_internal_route_field_supported(enum x3d_route_node_kind kind, const sulfur_x3d_field_definition *field)
{
    const char *name = field->name;
    switch (kind) {
    case ROUTE_PROTOTYPE:
    case ROUTE_SCRIPT:
        return field->access != SULFUR_X3D_INITIALIZE_ONLY;
    case ROUTE_DISPLACER:
        return x3d_internal_token_in("weight coordIndex displacements",name);
    case ROUTE_EXTRUSION:
        return x3d_internal_token_in("set_crossSection set_spine set_scale set_orientation",name);
    case ROUTE_ELEVATION:
        return strcmp(name,"set_height") == 0;
    case ROUTE_INDEX:
        return field->access == SULFUR_X3D_INPUT_ONLY && x3d_internal_token_in("set_coordIndex set_index",name);
    case ROUTE_TEXT:
        return strcmp(name,"string") == 0;
    case ROUTE_MOTION:
        return field->type != SULFUR_X3D_SFNODE;
    case ROUTE_GROUP:
        return x3d_internal_token_in("addChildren removeChildren children visible axisOfRotation level_changed",name);
    case ROUTE_INLINE:
        return x3d_internal_token_in("load url autoRefresh autoRefreshTimeLimit",name);
    case ROUTE_SENSOR: case ROUTE_BOOLEAN_FILTER: case ROUTE_BOOLEAN_TOGGLE: case ROUTE_TIME_TRIGGER:
    case ROUTE_BOOLEAN_TRIGGER: case ROUTE_INTEGER_TRIGGER: case ROUTE_INTEGER_SEQUENCE:
        return true;
    case ROUTE_TIMER:
        return strcmp(name,"description") != 0;
    case ROUTE_AUDIO_CLIP:
        return x3d_internal_token_in("loop pitch speed playbackRate detune frequency periodicWave position orientation trackCurrentView dopplerEnabled startTime stopTime "
            "pauseTime resumeTime gain enabled streamIdentifier buffer url duration_changed bufferDuration bufferLength channelCount elapsedTime isActive isPaused",name);
    case ROUTE_ACOUSTIC:
        return x3d_internal_token_in("enabled absorption diffuse refraction specular",name);
    case ROUTE_AUDIO_PROCESSOR:
        return x3d_internal_token_in("gain enabled channelCountMode channelInterpretation channelSelection delayTime frequency "
            "detune qualityFactor type startTime stopTime pauseTime resumeTime channelCount isActive isPaused elapsedTime "
            "threshold knee ratio attack release reduction fftSize minDecibels maxDecibels smoothingTimeConstant oversample streamIdentifier children",name);
    case ROUTE_SOUND:
        return x3d_internal_token_in("direction intensity location maxBack maxFront minBack minFront gain enabled coneInnerAngle "
            "coneOuterAngle coneOuterGain referenceDistance maxDistance rolloffFactor channelCount isActive children priority dopplerEnabled spatialize",name);
    case ROUTE_INTERPOLATOR:
        return x3d_internal_token_in("set_fraction key keyValue value_changed modifiedFraction_changed position_changed normal_changed",name);
    case ROUTE_TRANSFORM:
        return x3d_internal_token_in("addChildren removeChildren children visible translation rotation center scale scaleOrientation motionsEnabled",name);
    case ROUTE_MATERIAL:
        return x3d_internal_token_in("diffuseColor baseColor emissiveColor specularColor ambientIntensity transparency shininess metallic roughness",name);
    case ROUTE_LIGHT:
        return x3d_internal_token_in("color intensity on direction location",name);
    case ROUTE_IMAGE:
        return strcmp(name,"url") == 0;
    case ROUTE_TEXTURE:
        return x3d_internal_token_in("translation rotation scale center",name);
    case ROUTE_VIEW:
        return x3d_internal_token_in("set_bind isBound bindTime position orientation fieldOfView",name) && field->type != SULFUR_X3D_MFFLOAT;
    case ROUTE_NAVIGATION:
        return x3d_internal_token_in("set_bind isBound bindTime speed visibilityLimit headlight avatarSize transitionTime",name);
    case ROUTE_BACKGROUND:
        return x3d_internal_token_in("set_bind isBound bindTime transparency skyColor skyAngle groundColor groundAngle",name);
    case ROUTE_FOG:
        return x3d_internal_token_in("set_bind isBound bindTime color visibilityRange enabled fogType",name);
    case ROUTE_SWITCH:
        return field->type == SULFUR_X3D_MFNODE || strcmp(name,"whichChoice") == 0;
    case ROUTE_COORDINATE:
        return strcmp(name,"point") == 0;
    case ROUTE_NORMAL:
        return strcmp(name,"vector") == 0;
    default:
        return false;
    }
}

void *x3d_internal_grow_routes(void *storage, uint32_t count, uint32_t *capacity, size_t width)
{
    if (count < *capacity) {
        return storage;
    }
    const uint32_t next = *capacity == 0 ? 16 : *capacity*2;
    void *grown = realloc(storage,next*width);
    if (grown != NULL) {
        *capacity = next;
    }
    return grown;
}

static bool matches_route_target(const sulfur_x3d *model, const sulfur_x3d_node *node,
    enum x3d_route_node_kind kind, const struct x3d_binding *candidate)
{
    const sulfur_x3d_binding *binding = &candidate->published;
    if (binding->definition == UINT32_MAX) return false;
    if (kind == ROUTE_IMAGE && candidate->background != NULL) {
        const sulfur_texture_resource *texture = &model->bindings[node->id].image_binding;
        for (size_t face = 0; face < SULFUR_ENVIRONMENT_FACE_COUNT; ++face) {
            if (candidate->background->textures[face] == texture) return true;
        }
    }
    if (binding->mesh == UINT32_MAX) return false;
    switch (kind) {
    case ROUTE_ACOUSTIC:
        return binding->appearance < model->binding_count && model->bindings[binding->appearance].acoustic_source == node->id;
    case ROUTE_MATERIAL:
        return binding->appearance < model->binding_count && model->bindings[binding->appearance].source_material == node->id;
    case ROUTE_IMAGE: {
        const sulfur_texture_resource *texture = &model->bindings[node->id].image_binding;
        if (binding->appearance < model->binding_count &&
            model->bindings[binding->appearance].texture.texture == texture) return true;
        const uint32_t sides[] = {binding->material,binding->back_material};
        for (size_t side = 0; side < sizeof(sides)/sizeof(*sides); ++side) {
            if (sides[side] >= model->asset->material_count) continue;
            const sulfur_mesh_material *material = &model->asset->materials[sides[side]];
            const sulfur_mesh_map *maps[] = {&material->diffuse_map,&material->ambient_map,&material->specular_map,
                &material->shininess_map,&material->emissive_map,&material->normal_map,&material->pbr.normal_map,
                &material->pbr.occlusion_map,&material->pbr.metallic_map,&material->pbr.roughness_map};
            for (size_t i = 0; i < sizeof(maps)/sizeof(*maps); ++i) {
                if (maps[i]->texture == texture) return true;
            }
        }
        return false;
    }
    case ROUTE_TEXTURE:
        return binding->texture_transform == node->id;
    case ROUTE_COORDINATE:
        return candidate->deformation == NULL && binding->coord == node->id;
    case ROUTE_NORMAL:
        return candidate->deformation == NULL && binding->normal == node->id;
    case ROUTE_INDEX:
        return candidate->deformation == NULL && candidate->shape_geometry != NULL &&
            (candidate->shape_geometry->script_geometry || candidate->shape_geometry->animated_polygon) &&
            model->bindings[node->id].geometry == candidate->shape_geometry;
    case ROUTE_TEXT:
        return candidate->shape_geometry != NULL && candidate->shape_geometry->routed_text &&
            model->bindings[node->id].geometry == candidate->shape_geometry;
    case ROUTE_EXTRUSION:
        return candidate->shape_geometry != NULL && candidate->shape_geometry->extrusion != NULL &&
            model->bindings[node->id].geometry == candidate->shape_geometry;
    default:
        return false;
    }
}

sulfur_status x3d_internal_prepare_route_field(struct conversion *conversion, const struct inline_instance *scope,
    const sulfur_x3d_node *source, enum x3d_route_node_kind kind, const sulfur_x3d_field_definition *field,
    uint32_t *out)
{
    sulfur_x3d *root = conversion->composition->root;
    const sulfur_x3d *model = scope->model;
    uint32_t node = 0;
    for (; node < root->node_count; ++node) {
        if (root->route_nodes[node].scope == scope->scope && root->route_nodes[node].document_node == source->id) {
            break;
        }
    }
    if (node == root->node_count) {
        void *grown = x3d_internal_grow_routes(root->route_nodes,node,&root->node_capacity,sizeof(*root->route_nodes));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        root->route_nodes = grown;
        struct x3d_route_node *record = &root->route_nodes[root->node_count++];
        const struct x3d_binding *binding = &model->bindings[source->id];
        *record = (struct x3d_route_node){.scope = scope->scope,.source = x3d_document_route_source(scope->document,source->id),
            .document = scope->document,
            .document_node = source->id,.kind = kind,
            .generated_mesh_index = UINT32_MAX,
            .definition = binding->published.definition == UINT32_MAX ? UINT32_MAX : scope->definitions[binding->published.definition],
            .first_field = UINT32_MAX,.interpolator = UINT32_MAX,.angle_unit = conversion->angle_unit,
            .binding = binding,.major = (unsigned)strtoul(sulfur_x3d_get_information(scope->document)->version,NULL,10),.texture = binding->uv_transform,.visible = true};
        record->node_type = strdup(source->type);
        if (record->node_type == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        if (kind == ROUTE_SCRIPT && conversion->composition->config->enable_scripts) {
            const sulfur_status status = x3d_internal_prepare_script_source(conversion,source,record);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (kind == ROUTE_EXTRUSION || kind == ROUTE_ELEVATION || kind == ROUTE_INDEX || kind == ROUTE_TEXT) {
            record->generated_mesh = binding->geometry;
            record->generated_mesh_index = binding->published.mesh == UINT32_MAX ? UINT32_MAX :
                model->mesh_offset + binding->published.mesh;
        }
        if (kind == ROUTE_BOOLEAN_TOGGLE) {
            const sulfur_x3d_field *toggle = sulfur_x3d_find_field(scope->document, source->id, "toggle");
            record->toggle = toggle != NULL && toggle->value.boolean;
        } else if (kind == ROUTE_INTEGER_TRIGGER) {
            const sulfur_x3d_field *key = sulfur_x3d_find_field(scope->document,source->id,"integerKey");
            record->integer_key = key != NULL ? key->value.integers[0] : -1;
        } else if (kind == ROUTE_INTEGER_SEQUENCE) {
            const char *const names[] = {"key","keyValue"};
            for (unsigned i = 0; i < 2; ++i) {
                const sulfur_x3d_field *array = sulfur_x3d_find_field(scope->document,source->id,names[i]);
                if (array == NULL || array->count == 0) continue;
                record->sequence_count[i] = array->count;
                record->sequence[i] = malloc(array->count*sizeof(*record->sequence[i]));
                if (record->sequence[i] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                for (size_t j = 0; j < array->count; ++j) {
                    record->sequence[i][j] = i == 0 ? array->value.numbers[j] : array->value.integers[j];
                }
            }
            if (sulfur_animation_validate_integer_sequence(record->sequence[0],record->sequence_count[0],true) !=
                SULFUR_STATUS_SUCCESS)
                return x3d_internal_invalid_field(conversion,source,"key","Sequencer keys must be nondecreasing");
            if (record->sequence_count[0] != record->sequence_count[1])
                return x3d_internal_invalid_field(conversion,source,"keyValue","Sequencer requires one value per key");
        }
        if (kind == ROUTE_SENSOR) {
            const sulfur_status status = x3d_internal_prepare_sensor_config(conversion,scope,source,record);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (strcmp(source->type,"Anchor") == 0) {
            const sulfur_status status = x3d_internal_prepare_anchor_config(conversion,source,record);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (kind == ROUTE_INLINE) {
            enum { URL_LIST_LIMIT = 65536, URL_COUNT_LIMIT = 128 };
            const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document,source->id,"url");
            record->inline_url_count = field != NULL ? field->count : 0;
            if (record->inline_url_count > URL_COUNT_LIMIT) return SULFUR_STATUS_INVALID_RANGE;
            for (size_t i = 0; i < record->inline_url_count; ++i) {
                const size_t bytes = strlen(field->value.strings[i])+1;
                if (bytes > URL_LIST_LIMIT-record->inline_url_bytes) return SULFUR_STATUS_INVALID_RANGE;
                record->inline_url_bytes += bytes;
            }
            if (record->inline_url_bytes != 0) {
                record->inline_urls = malloc(record->inline_url_bytes);
                if (record->inline_urls == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                char *destination = record->inline_urls;
                for (size_t i = 0; i < record->inline_url_count; ++i) {
                    const size_t bytes = strlen(field->value.strings[i])+1;
                    memcpy(destination,field->value.strings[i],bytes);
                    destination += bytes;
                }
            }
            const char *base = x3d_document_url_source(conversion->document,source->id,"url",NULL);
            record->inline_source = strdup(base != NULL ? base : "");
            if (record->inline_source == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            record->inline_depth = scope->depth+x3d_document_dependency_depth(scope->document,source->id);
            for (const struct inline_instance *ancestor = scope; ancestor != NULL; ancestor = ancestor->parent) {
                const char *source = sulfur_x3d_get_information(ancestor->document)->source;
                if (source != NULL && *source != '\0') {
                    const size_t bytes = strlen(source)+1;
                    if (bytes > URL_LIST_LIMIT-record->inline_ancestor_bytes) return SULFUR_STATUS_INVALID_RANGE;
                    char *names = realloc(record->inline_ancestors,record->inline_ancestor_bytes+bytes);
                    if (names == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                    memcpy(names+record->inline_ancestor_bytes,source,bytes);
                    record->inline_ancestors = names;
                    record->inline_ancestor_bytes += bytes;
                }
            }
            record->inline_load = x3d_internal_document_boolean(conversion,source,"load");
            record->inline_unit_meters = model->asset->unit_meters;
            if (scope->children != NULL && scope->children[source->id] != NULL) {
                record->inline_loaded = true;
                record->inline_preferred = scope->children[source->id]->candidate;
            } else if (record->inline_load && record->inline_url_count != 0) {
                record->inline_status = SULFUR_STATUS_TRANSFER_FAILED;
            }
            const sulfur_x3d_field *refresh = sulfur_x3d_find_field(conversion->document,source->id,"autoRefresh");
            const sulfur_x3d_field *limit = sulfur_x3d_find_field(conversion->document,source->id,"autoRefreshTimeLimit");
            record->refresh_interval = refresh != NULL ? refresh->value.numbers[0] : 0;
            record->refresh_limit = limit != NULL ? limit->value.numbers[0] : 3600;
        }
        if (kind == ROUTE_INTERPOLATOR && binding->interpolator != NULL) {
            record->interpolator = binding->interpolator->index;
            for (uint32_t i = 0; i < node; ++i) {
                if (root->route_nodes[i].binding != binding) continue;
                if (root->interpolator_count >= X3D_INTERPOLATOR_COUNT) return SULFUR_STATUS_INVALID_RANGE;
                struct x3d_interpolator *copy = malloc(sizeof(*copy));
                if (copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                grown = realloc(root->interpolators,(root->interpolator_count+1)*sizeof(*root->interpolators));
                if (grown == NULL) {
                    free(copy);
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                root->interpolators = grown;
                *copy = *binding->interpolator;
                copy->index = root->interpolator_count;
                record->interpolator = copy->index;
                root->interpolators[root->interpolator_count++] = copy;
                break;
            }
        }
        if (kind == ROUTE_TRANSFORM || kind == ROUTE_VIEW) {
            record->transform = (sulfur_spatial_transform){
                .translation = x3d_internal_transform_vector(conversion,source,kind == ROUTE_VIEW ? "position" : "translation",
                    kind == ROUTE_VIEW ? (sulfur_vec3d){0,0,10} : (sulfur_vec3d){0}),
                .center = x3d_internal_transform_vector(conversion,source,"center",(sulfur_vec3d){0}),
                .scale = x3d_internal_transform_vector(conversion,source,"scale",(sulfur_vec3d){1,1,1}),
                .rotation = {0,0,0,1}, .scale_orientation = {0,0,0,1},
            };
            const sulfur_status status = x3d_internal_transform_rotation(conversion,source,kind == ROUTE_VIEW ? "orientation" : "rotation",
                &record->transform.rotation);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (kind == ROUTE_TRANSFORM) {
                const sulfur_status scale = x3d_internal_transform_rotation(conversion,source,"scaleOrientation",&record->transform.scale_orientation);
                if (scale != SULFUR_STATUS_SUCCESS) return scale;
                const sulfur_x3d_field *visible = sulfur_x3d_find_field(scope->document,source->id,"visible");
                record->visible = (visible == NULL || visible->value.boolean) && !x3d_document_behavior_node(scope->document,source->id);
            }
        } else if (kind == ROUTE_MOTION) {
            const sulfur_status status = x3d_internal_prepare_motion(conversion,source,&record->motion);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        } else if (kind == ROUTE_DISPLACER) {
            const sulfur_x3d_field *index = sulfur_x3d_find_field(scope->document,source->id,"coordIndex");
            const sulfur_x3d_field *offset = sulfur_x3d_find_field(scope->document,source->id,"displacements");
            if (index != NULL && index->count != 0) {
                record->displacer_index_count = index->count;
                record->displacer_indices = malloc(index->count*sizeof(*record->displacer_indices));
                if (record->displacer_indices == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                memcpy(record->displacer_indices,index->value.integers,index->count*sizeof(*record->displacer_indices));
            }
            if (offset != NULL && offset->count != 0) {
                record->displacement_count = offset->count;
                record->displacements = malloc(offset->count*3*sizeof(*record->displacements));
                if (record->displacements == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                memcpy(record->displacements,offset->value.numbers,offset->count*3*sizeof(*record->displacements));
            }
            for (uint32_t i = 0; i < model->binding_count; ++i) {
                const struct x3d_deformation *deform = model->bindings[i].deformation;
                for (uint32_t j = 0; deform != NULL && j < deform->morph_count; ++j) {
                    record->target_count += deform->sources[j] == source->id;
                }
            }
            if (record->target_count > X3D_ROUTE_TARGET_LIMIT-root->route_target_count) return SULFUR_STATUS_INVALID_RANGE;
            root->route_target_count += record->target_count;
            if (record->target_count != 0) {
                record->targets = malloc((size_t)record->target_count*sizeof(*record->targets));
                record->morph_channels = malloc((size_t)record->target_count*sizeof(*record->morph_channels));
                record->target_deformations = malloc((size_t)record->target_count*sizeof(*record->target_deformations));
                if (record->targets == NULL || record->morph_channels == NULL || record->target_deformations == NULL) {
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                uint32_t at = 0;
                for (uint32_t i = 0; i < model->binding_count; ++i) {
                    const struct x3d_binding *binding = &model->bindings[i];
                    const struct x3d_deformation *deform = binding->deformation;
                    for (uint32_t j = 0; deform != NULL && j < deform->morph_count; ++j) {
                        if (deform->sources[j] == source->id) {
                            record->targets[at] = scope->definitions[binding->published.definition];
                            record->target_deformations[at] = deform;
                            record->morph_channels[at++] = j;
                        }
                    }
                }
            }
        } else if (kind == ROUTE_MATERIAL || kind == ROUTE_TEXTURE || kind == ROUTE_IMAGE || kind == ROUTE_ACOUSTIC ||
            kind == ROUTE_COORDINATE || kind == ROUTE_NORMAL || kind == ROUTE_INDEX || kind == ROUTE_TEXT || kind == ROUTE_EXTRUSION) {
            if (kind == ROUTE_COORDINATE || kind == ROUTE_NORMAL) {
                const sulfur_x3d_field *authored = sulfur_x3d_find_field(scope->document,source->id,
                    kind == ROUTE_COORDINATE ? "point" : "vector");
                record->authored_count = authored != NULL ? (uint32_t)authored->count : 0;
            }
            for (uint32_t i = 0; i < model->binding_count; ++i) {
                record->target_count += matches_route_target(model,source,kind,&model->bindings[i]);
            }
            if (record->target_count > X3D_ROUTE_TARGET_LIMIT-root->route_target_count) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            root->route_target_count += record->target_count;
            if (record->target_count != 0) {
                record->targets = malloc(record->target_count*sizeof(*record->targets));
                if (record->targets == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                if (kind == ROUTE_COORDINATE || kind == ROUTE_NORMAL || kind == ROUTE_INDEX || kind == ROUTE_TEXT ||
                    kind == ROUTE_EXTRUSION) {
                    record->target_meshes = calloc(record->target_count,sizeof(*record->target_meshes));
                    if (record->target_meshes == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                uint32_t at = 0;
                for (uint32_t i = 0; i < model->binding_count; ++i) {
                    const struct x3d_binding *candidate = &model->bindings[i];
                    if (matches_route_target(model,source,kind,candidate)) {
                        record->targets[at] = scope->definitions[candidate->published.definition];
                        if (record->target_meshes != NULL) {
                            for (const struct x3d_mesh *mesh = model->meshes; mesh != NULL; mesh = mesh->next) {
                                if (mesh->index == candidate->published.mesh) {
                                    record->target_meshes[at] = mesh;
                                    break;
                                }
                            }
                        }
                        ++at;
                    }
                }
            }
        }
    }
    if (field == NULL) {
        *out = node;
        return SULFUR_STATUS_SUCCESS;
    }
    struct x3d_route_node *record = &root->route_nodes[node];
    for (uint32_t i = record->first_field; i != UINT32_MAX; i = root->route_fields[i].next) {
        if (root->route_fields[i].definition == field) {
            *out = i;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    void *grown = x3d_internal_grow_routes(root->route_fields,root->field_count,&root->field_capacity,sizeof(*root->route_fields));
    if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    root->route_fields = grown;
    *out = root->field_count++;
    root->route_fields[*out] = (struct x3d_route_field){field,node,record->first_field};
    record->first_field = *out;
    return SULFUR_STATUS_SUCCESS;
}

bool x3d_internal_scene_statement(const sulfur_x3d_document *document,const sulfur_x3d_node *node)
{
    for (const sulfur_x3d_node *parent = sulfur_x3d_get_node(document,node->parent); parent != NULL;
        parent = sulfur_x3d_get_node(document,parent->parent)) {
        if (x3d_internal_token_in("ProtoDeclare Script",parent->type)) return false;
    }
    return true;
}

uint32_t x3d_internal_find_name(const sulfur_x3d *model,uint32_t scope,uint32_t name_scope,const char *name,bool imported)
{
    for (uint32_t i = 0; i < model->name_count; ++i) {
        const sulfur_x3d_name_information *entry = &model->names[i].info;
        if (entry->scope == scope && model->names[i].name_scope == name_scope &&
            (entry->inline_name != NULL) == imported && strcmp(entry->name,name) == 0) return i;
    }
    return UINT32_MAX;
}

bool x3d_internal_route_access(const sulfur_x3d_field_definition *field,bool output)
{
    return field->access == SULFUR_X3D_INPUT_OUTPUT ||
        field->access == (output ? SULFUR_X3D_OUTPUT_ONLY : SULFUR_X3D_INPUT_ONLY);
}

static bool route_alias(const sulfur_x3d_field_definition *field,const char *name,bool output)
{
    if (field->access != SULFUR_X3D_INPUT_OUTPUT) return false;
    if (!output) return strncmp(name,"set_",4) == 0 && strcmp(name+4,field->name) == 0;
    const size_t length = strlen(field->name);
    return strncmp(name,field->name,length) == 0 && strcmp(name+length,"_changed") == 0;
}

const sulfur_x3d_field_definition *x3d_internal_resolve_route_field(const sulfur_x3d_document *document,
    const sulfur_x3d_node *node,const char *name,unsigned major,bool output)
{
    if (strcmp(node->type,"ProtoInstance") != 0 && strcmp(node->type,"Script") != 0)
        return sulfur_x3d_resolve_event_field(node->type,name,major,output);
    if (strcmp(node->type,"Script") == 0) {
        const sulfur_x3d_field_definition *builtin = sulfur_x3d_resolve_event_field(node->type,name,major,output);
        if (builtin != NULL && strcmp(builtin->name,"url") == 0) return builtin;
    }
    size_t count;
    const sulfur_x3d_field_definition *fields = x3d_document_proto_fields(document,node->id,&count);
    const sulfur_x3d_field_definition *alias = NULL;
    for (size_t i = 0; i < count; ++i) {
        if (strcmp(fields[i].name,name) == 0) return x3d_internal_route_access(&fields[i],output) ? &fields[i] : NULL;
        if (route_alias(&fields[i],name,output)) alias = &fields[i];
    }
    return alias;
}

/* HAnim 1 joint names still appear in ROUTEs after the skeleton DEF was renamed. */
static const sulfur_x3d_node *route_def(const sulfur_x3d_document *document, uint32_t id, const char *name)
{
    const sulfur_x3d_node *node = x3d_document_find_def(document, id, name);
    if (node != NULL || name == NULL) {
        return node;
    }
    static const char *const legacy[][2] = {
        {"_l_ankle", "_l_talocrural"},
        {"_r_ankle", "_r_talocrural"},
        {"_l_wrist", "_l_radiocarpal"},
        {"_r_wrist", "_r_radiocarpal"},
        {"_l_midtarsal", "_l_metatarsophalangeal_2"},
        {"_r_midtarsal", "_r_metatarsophalangeal_2"},
    };
    const size_t length = strlen(name);
    for (size_t i = 0; i < sizeof(legacy) / sizeof(*legacy); ++i) {
        const size_t from_length = strlen(legacy[i][0]);
        const size_t to_length = strlen(legacy[i][1]);
        if (length < from_length || strcmp(name + length - from_length, legacy[i][0]) != 0) {
            continue;
        }
        const size_t prefix = length - from_length;
        if (prefix > 160 || to_length > 80) {
            continue;
        }
        char renamed[256];
        memcpy(renamed, name, prefix);
        memcpy(renamed + prefix, legacy[i][1], to_length + 1);
        node = x3d_document_find_def(document, id, renamed);
        if (node != NULL) {
            return node;
        }
    }
    return NULL;
}

sulfur_status x3d_internal_prepare_routes(struct composition *composition, const struct inline_instance *scope)
{
    sulfur_x3d *root = composition->root;
    const sulfur_x3d_information *document = sulfur_x3d_get_information(scope->document);
    struct conversion conversion = {.composition = composition,.model = root,.document = scope->document,.angle_unit = 1};
    for (size_t i = 0; i < document->metadata_count; ++i) {
        const sulfur_x3d_metadata *metadata = sulfur_x3d_get_metadata(scope->document,i);
        if (metadata->kind == SULFUR_X3D_UNIT && strcmp(metadata->category,"angle") == 0) {
            conversion.angle_unit = metadata->conversion_factor;
        }
    }
    sulfur_status status = x3d_internal_prepare_names(&conversion,scope);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const unsigned version = (unsigned)strtoul(document->version,NULL,10);
    status = x3d_internal_prepare_proto_routes(&conversion, scope, version);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    static const char *const sensor_fields[] = {"enabled","description","autoOffset","axisRotation","minPosition",
        "maxPosition","offset","diskAngle","minAngle","maxAngle","deletionAllowed","center","size","isActive","isOver",
        "touchTime","hitPoint_changed","hitNormal_changed","hitTexCoord_changed","translation_changed",
        "trackPoint_changed","rotation_changed","actionKeyPress","actionKeyRelease","keyPress","keyRelease","shiftKey",
        "controlKey","altKey","enteredText","finalText","enterTime","exitTime","position_changed","orientation_changed",
        "centerOfRotation_changed","collideTime","targetObject"};
    for (uint32_t i = 0; i < document->node_count; ++i) {
        const sulfur_x3d_node *source = sulfur_x3d_get_node(scope->document,i);
        const bool displacer = strcmp(source->type,"HAnimDisplacer") == 0 && x3d_internal_scene_statement(scope->document,source);
        const bool motion = strcmp(source->type,"HAnimMotion") == 0 && x3d_internal_scene_statement(scope->document,source);
        const bool utility = x3d_internal_event_utility(source->type) && x3d_internal_scene_statement(scope->document,source);
        const bool script_node = strcmp(source->type,"Script") == 0 && x3d_internal_scene_statement(scope->document,source);
        root->has_scripts |= script_node;
        const bool script = composition->config->enable_scripts && script_node;
        const struct x3d_mesh *geometry = scope->model->bindings[i].geometry;
        const bool indexed = geometry != NULL && (geometry->script_geometry || geometry->animated_polygon) &&
            geometry->geometry_source == i;
        const bool extrusion = geometry != NULL && geometry->extrusion != NULL &&
            geometry->geometry_source == i && source->def != NULL;
        const bool image = source->def != NULL && scope->model->bindings[i].texture_resolved &&
            strcmp(source->type,"ImageTexture") == 0;
        const bool acoustic = scope->model->bindings[i].acoustic_authored;
        if (source->use != NULL || (scope->model->bindings[i].published.definition == UINT32_MAX &&
            !displacer && !motion && !utility && !script && !indexed && !extrusion && !image && !acoustic)) continue;
        const bool sensor = x3d_internal_sensor_kind(source->type) != SENSOR_NONE;
        const bool group = x3d_internal_grouping_node(source->type);
        const bool inline_node = strcmp(source->type,"Inline") == 0;
        const bool hanim = x3d_internal_hanim_transform(source->type) || strcmp(source->type,"HAnimSegment") == 0;
        const bool audio = acoustic || x3d_internal_audio_source_node(source->type) || x3d_internal_audio_group_node(source->type);
        if (!sensor && !group && !inline_node && !hanim && !displacer && !motion && !utility && !script &&
            !indexed && !extrusion && !image && !audio) continue;
        if (root->node_count >= X3D_ROUTE_TARGET_LIMIT) return SULFUR_STATUS_INVALID_RANGE;
        uint32_t index;
        const enum x3d_route_node_kind kind = x3d_internal_route_node_kind(source);
        sulfur_status status = x3d_internal_prepare_route_field(&conversion,scope,source,kind,NULL,&index);
        const char *const group_fields[] = {"addChildren","removeChildren","children","axisOfRotation"};
        const char *const inline_fields[] = {"load","url","autoRefresh","autoRefreshTimeLimit"};
        const char *const hanim_fields[] = {"visible","translation","rotation","center","scale","scaleOrientation","motionsEnabled"};
        const char *const displacer_fields[] = {"weight","coordIndex","displacements"};
        const char *const utility_fields[] = {"set_boolean","inputTrue","inputFalse","inputNegate","triggerTime",
            "set_triggerTime","triggerTrue","integerKey","triggerValue","next","previous","set_fraction","key","keyValue","value_changed"};
        const char *const extrusion_fields[] = {"set_crossSection","set_spine","set_scale","set_orientation"};
        const char *const *fields[] = {sensor_fields,group_fields,inline_fields,hanim_fields,displacer_fields,utility_fields,
            extrusion_fields};
        const size_t counts[] = {sensor ? sizeof(sensor_fields)/sizeof(*sensor_fields) : 0,
            group ? sizeof(group_fields)/sizeof(*group_fields) : 0,
            inline_node ? sizeof(inline_fields)/sizeof(*inline_fields) : 0,
            hanim ? sizeof(hanim_fields)/sizeof(*hanim_fields) : 0, displacer ? sizeof(displacer_fields)/sizeof(*displacer_fields) : 0,
            utility ? sizeof(utility_fields)/sizeof(*utility_fields) : 0,
            extrusion ? sizeof(extrusion_fields)/sizeof(*extrusion_fields) : 0};
        const unsigned version = (unsigned)strtoul(document->version,NULL,10);
        for (size_t set = 0; set < sizeof(fields)/sizeof(*fields); ++set) {
            for (size_t j = 0; j < counts[set] && status == SULFUR_STATUS_SUCCESS; ++j) {
                const sulfur_x3d_field_definition *field = sulfur_x3d_find_field_definition(source->type,fields[set][j],version);
                if (field != NULL) status = x3d_internal_prepare_route_field(&conversion,scope,source,kind,field,&index);
            }
        }
        if (image && status == SULFUR_STATUS_SUCCESS)
            status = x3d_internal_prepare_route_field(&conversion,scope,source,kind,
                sulfur_x3d_find_field_definition("ImageTexture","url",version),&index);
        if ((motion || audio) && status == SULFUR_STATUS_SUCCESS) {
            size_t field_count;
            const sulfur_x3d_field_definition *definitions = sulfur_x3d_get_field_definitions(source->type,&field_count);
            for (size_t j = 0; j < field_count && status == SULFUR_STATUS_SUCCESS; ++j) {
                if (x3d_internal_route_field_supported(kind,&definitions[j]) && (!audio || version >= definitions[j].minimum_major))
                    status = x3d_internal_prepare_route_field(&conversion,scope,source,kind,&definitions[j],&index);
            }
        }
        if (script && status == SULFUR_STATUS_SUCCESS) {
            status = x3d_internal_prepare_route_field(&conversion,scope,source,kind,
                sulfur_x3d_find_field_definition("Script","url",version),&index);
            const sulfur_x3d_field_definition *load = sulfur_x3d_find_field_definition("Script","load",version);
            if (load != NULL && status == SULFUR_STATUS_SUCCESS)
                status = x3d_internal_prepare_route_field(&conversion,scope,source,kind,load,&index);
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_prepare_script_references(&conversion,scope,source);
            size_t field_count;
            const sulfur_x3d_field_definition *definitions = sulfur_x3d_get_script_fields(scope->document,i,&field_count);
            for (size_t j = 0; j < field_count && status == SULFUR_STATUS_SUCCESS; ++j) {
                if (strcmp(definitions[j].name,"url") != 0 && x3d_internal_route_field_supported(ROUTE_SCRIPT,&definitions[j]))
                    status = x3d_internal_prepare_route_field(&conversion,scope,source,kind,&definitions[j],&index);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    sulfur_status associated = x3d_internal_prepare_motion_associations(&conversion,scope);
    if (associated != SULFUR_STATUS_SUCCESS) return associated;
    for (uint32_t i = 0; i < document->node_count; ++i) {
        const sulfur_x3d_node *source = sulfur_x3d_get_node(scope->document,i);
        if (strcmp(source->type,"ROUTE") != 0) continue;
        if (!x3d_internal_scene_statement(scope->document,source)) continue;
        if (root->route_count >= X3D_ROUTE_LIMIT-root->proto_route_count) return SULFUR_STATUS_INVALID_RANGE;
        const sulfur_status alive = x3d_internal_composition_status(composition);
        if (alive != SULFUR_STATUS_SUCCESS) return alive;
        void *grown = x3d_internal_grow_routes(root->routes,root->route_count,&root->route_capacity,sizeof(*root->routes));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        root->routes = grown;
        struct x3d_route *route = &root->routes[root->route_count++];
        *route = (struct x3d_route){.info = {.document = scope->model->document_index,.scope = scope->scope,
            .source_node = i,.status = SULFUR_X3D_ROUTE_INVALID},.from = UINT32_MAX,.to = UINT32_MAX,
            .from_import = UINT32_MAX,.to_import = UINT32_MAX};
        const char *const names[] = {"fromNode","fromField","toNode","toField"};
        const char **values[] = {&route->info.from_node,&route->info.from_field,&route->info.to_node,&route->info.to_field};
        const char *bad_field = NULL;
        for (unsigned k = 0; k < 4; ++k) {
            const sulfur_x3d_field *field = sulfur_x3d_find_field(scope->document,i,names[k]);
            *values[k] = strdup(field != NULL ? field->value.strings[0] : "");
            if (*values[k] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            if (**values[k] == '\0' && bad_field == NULL) bad_field = names[k];
        }
        const char *reason = "ROUTE requires four non-empty endpoint attributes";
        bool deferred = false, unsupported_route = false;
        const uint32_t name_scope = x3d_document_name_scope(scope->document,i);
        const sulfur_x3d_node *from = route_def(scope->document,i,route->info.from_node);
        const sulfur_x3d_node *to = route_def(scope->document,i,route->info.to_node);
        if (from == NULL) route->from_import = x3d_internal_find_name(root,scope->scope,name_scope,route->info.from_node,true);
        if (to == NULL) route->to_import = x3d_internal_find_name(root,scope->scope,name_scope,route->info.to_node,true);
        if (bad_field == NULL && (route->from_import != UINT32_MAX || route->to_import != UINT32_MAX)) {
            const sulfur_x3d_node *nodes[] = {from,to};
            const char *fields[] = {route->info.from_field,route->info.to_field};
            const uint32_t imports[] = {route->from_import,route->to_import};
            uint32_t *indexes[] = {&route->from,&route->to};
            unsigned endpoint = 0;
            for (; endpoint < 2; ++endpoint) {
                if (imports[endpoint] != UINT32_MAX) {
                    if (root->names[imports[endpoint]].info.status != SULFUR_X3D_NAME_INVALID) continue;
                    reason = "ROUTE refers to an invalid IMPORT declaration";
                    break;
                }
                const sulfur_x3d_node *local = nodes[endpoint];
                if (local == NULL || !x3d_internal_scene_statement(scope->document,local)) {
                    reason = "ROUTE DEF is missing from this document namespace";
                    break;
                }
                const enum x3d_route_node_kind kind = x3d_internal_route_node_kind(local);
                const sulfur_x3d_field_definition *field = x3d_internal_resolve_route_field(scope->document,local,fields[endpoint],version,endpoint == 0);
                if (field == NULL || !x3d_internal_route_field_supported(kind,field)) {
                    reason = "Local ROUTE field is unavailable or has incompatible access";
                    break;
                }
                status = x3d_internal_prepare_route_field(&conversion,scope,local,kind,field,indexes[endpoint]);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
            if (endpoint == 2) {
                route->info.status = SULFUR_X3D_ROUTE_PENDING;
                x3d_internal_conversion_diagnostic(&route->info.diagnostic,SULFUR_X3D_DIAGNOSTIC_NONE,source,NULL,"");
                x3d_internal_diagnostic_source(&route->info.diagnostic,scope->document);
                continue;
            }
            bad_field = names[2*endpoint];
        }
        if (bad_field == NULL && (from == NULL || to == NULL || !x3d_internal_scene_statement(scope->document,from) ||
            !x3d_internal_scene_statement(scope->document,to))) {
            bad_field = from == NULL ? "fromNode" : "toNode";
            reason = "ROUTE DEF is missing from this document namespace";
        }
        if (bad_field == NULL) {
            const sulfur_x3d_field_definition *output = x3d_internal_resolve_route_field(scope->document,from,route->info.from_field,version,true);
            const sulfur_x3d_field_definition *input = x3d_internal_resolve_route_field(scope->document,to,route->info.to_field,version,false);
            const enum x3d_route_node_kind from_kind = x3d_internal_route_node_kind(from), to_kind = x3d_internal_route_node_kind(to);
            const bool defer_from = x3d_internal_deferred_node(from) && !(composition->config->enable_scripts && from_kind == ROUTE_SCRIPT);
            const bool defer_to = x3d_internal_deferred_node(to) && !(composition->config->enable_scripts && to_kind == ROUTE_SCRIPT);
            if (defer_from || defer_to) {
                route->info.status = SULFUR_X3D_ROUTE_UNSUPPORTED;
                bad_field = defer_from ? "fromField" : "toField";
                deferred = true;
                reason = "ROUTE depends on document-supplied execution";
            } else if ((!from->recognized && output == NULL) || (!to->recognized && input == NULL)) {
                route->info.status = SULFUR_X3D_ROUTE_UNSUPPORTED;
                bad_field = !from->recognized && output == NULL ? "fromField" : "toField";
                unsupported_route = true;
                reason = "ROUTE endpoint belongs to an unsupported node";
            } else if (output == NULL || input == NULL) {
                bad_field = output == NULL ? "fromField" : "toField";
                reason = "ROUTE field is unavailable or has incompatible access";
            } else if (output->type != input->type) {
                reason = "ROUTE requires identical X3D field types";
                route->info.type = output->type;
            } else if (!x3d_internal_route_field_supported(from_kind,output) || !x3d_internal_route_field_supported(to_kind,input)) {
                route->info.type = output->type;
                route->info.status = SULFUR_X3D_ROUTE_UNSUPPORTED;
                bad_field = !x3d_internal_route_field_supported(from_kind,output) ? "fromField" : "toField";
                unsupported_route = true;
                reason = "ROUTE field has no runtime support";
            } else if ((from_kind == ROUTE_SENSOR && scope->model->bindings[from->id].published.definition == UINT32_MAX) ||
                (to_kind == ROUTE_SENSOR && scope->model->bindings[to->id].published.definition == UINT32_MAX) ||
                (from_kind == ROUTE_INTERPOLATOR && scope->model->bindings[from->id].interpolator == NULL) ||
                (to_kind == ROUTE_INTERPOLATOR && scope->model->bindings[to->id].interpolator == NULL)) {
                route->info.type = output->type;
                route->info.status = SULFUR_X3D_ROUTE_UNSUPPORTED;
                reason = "ROUTE endpoint is unavailable in the converted scene";
            } else {
                sulfur_status status = x3d_internal_prepare_route_field(&conversion,scope,from,from_kind,output,&route->from);
                if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_prepare_route_field(&conversion,scope,to,to_kind,input,&route->to);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                route->info.type = output->type;
                route->info.status = SULFUR_X3D_ROUTE_ACTIVE;
                for (uint32_t r = 0; r+1 < root->route_count; ++r) {
                    if (root->routes[r].from == route->from && root->routes[r].to == route->to) {
                        route->info.status = SULFUR_X3D_ROUTE_DUPLICATE;
                        break;
                    }
                }
                x3d_internal_conversion_diagnostic(&route->info.diagnostic,SULFUR_X3D_DIAGNOSTIC_NONE,source,NULL,"");
                x3d_internal_diagnostic_source(&route->info.diagnostic,scope->document);
                continue;
            }
        }
        char description[192];
        snprintf(description,sizeof(description),"%s (%.28s.%.24s → %.28s.%.24s)",reason,
            route->info.from_node,route->info.from_field,route->info.to_node,route->info.to_field);
        x3d_internal_conversion_diagnostic(&route->info.diagnostic, deferred ? SULFUR_X3D_DIAGNOSTIC_DEFERRED_EXECUTION :
            unsupported_route ? SULFUR_X3D_DIAGNOSTIC_UNSUPPORTED_RUNTIME : SULFUR_X3D_DIAGNOSTIC_ROUTE,
            source,bad_field,description);
        x3d_internal_diagnostic_source(&route->info.diagnostic,scope->document);
        x3d_internal_conversion_warning(&conversion,source,bad_field,description,route->info.diagnostic.kind, false);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_x3d_route_trace *trace_connection(sulfur_x3d_runtime *runtime,sulfur_event_connection connection)
{
    for (uint32_t i = 0; i < runtime->model->route_count; ++i) {
        if (runtime->routes[i].connection == connection && runtime->routes[i].info.status == SULFUR_X3D_ROUTE_ACTIVE)
            return &runtime->trace[i];
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted == NULL) continue;
        sulfur_x3d_route_trace *trace = trace_connection(mounted,connection);
        if (trace != NULL) return trace;
    }
    return NULL;
}

static size_t route_payload_bytes(const void *data, void *user)
{
    (void)user;
    const struct x3d_event_value *payload = data;
    if (payload->text != NULL) return strlen(payload->text)+1;
    if (payload->strings != NULL) return payload->bytes;
    if (payload->nodes != NULL) return payload->count*sizeof(*payload->nodes);
    return payload->values == NULL ? 0 :
        payload->count <= SIZE_MAX/sizeof(double) ? payload->count*sizeof(double) : SIZE_MAX;
}

static void destroy_route_payload(void *data, void *user)
{
    (void)user;
    struct x3d_event_value *payload = data;
    free((void *)payload->values);
    free((void *)payload->text);
    free((void *)payload->nodes);
    free((void *)payload->strings);
}

static sulfur_status copy_route_payload(void *destination, const void *source, void *user)
{
    (void)user;
    const struct x3d_event_value *from = source;
    struct x3d_event_value *to = destination;
    *to = *from;
    to->values = NULL;
    to->text = NULL;
    to->nodes = NULL;
    to->strings = NULL;
    if (from->nodes != NULL && from->count != 0) {
        const size_t bytes = from->count*sizeof(*from->nodes);
        uint32_t *nodes = malloc(bytes);
        if (nodes == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(nodes,from->nodes,bytes);
        to->nodes = nodes;
    }
    if (from->strings != NULL && from->bytes != 0) {
        char *strings = malloc(from->bytes);
        if (strings == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(strings,from->strings,from->bytes);
        to->strings = strings;
    }
    if (from->text != NULL) {
        to->text = strdup(from->text);
        if (to->text == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (from->values != NULL && from->count != 0) {
        const size_t size = route_payload_bytes(source,NULL);
        double *values = malloc(size);
        if (values == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memcpy(values,from->values,size);
        to->values = values;
    }
    return SULFUR_STATUS_SUCCESS;
}

#define ROUTE_TYPE(type) [SULFUR_X3D_##type] = {sizeof(struct x3d_event_value),copy_route_payload,destroy_route_payload,NULL,route_payload_bytes}
const sulfur_event_type x3d_internal_route_payload_types[] = {
    ROUTE_TYPE(SFBOOL), ROUTE_TYPE(SFINT32), ROUTE_TYPE(SFTIME), ROUTE_TYPE(SFFLOAT),
    ROUTE_TYPE(SFVEC2F), ROUTE_TYPE(SFVEC3F), ROUTE_TYPE(SFROTATION), ROUTE_TYPE(SFCOLOR), ROUTE_TYPE(SFSTRING),
    ROUTE_TYPE(MFFLOAT), ROUTE_TYPE(MFVEC2F), ROUTE_TYPE(MFVEC3F), ROUTE_TYPE(MFSTRING),
    ROUTE_TYPE(SFNODE), ROUTE_TYPE(MFNODE), ROUTE_TYPE(MFBOOL),
    ROUTE_TYPE(SFDOUBLE), ROUTE_TYPE(SFVEC3D), ROUTE_TYPE(SFVEC4F), ROUTE_TYPE(SFCOLORRGBA), ROUTE_TYPE(SFIMAGE),
    ROUTE_TYPE(MFINT32), ROUTE_TYPE(MFDOUBLE), ROUTE_TYPE(MFVEC3D), ROUTE_TYPE(MFCOLOR), ROUTE_TYPE(MFCOLORRGBA),
    ROUTE_TYPE(MFROTATION), ROUTE_TYPE(MFVEC2D), ROUTE_TYPE(MFTIME),
    ROUTE_TYPE(SFVEC2D), ROUTE_TYPE(SFVEC4D), ROUTE_TYPE(MFVEC4F), ROUTE_TYPE(MFVEC4D),
    ROUTE_TYPE(SFMATRIX3F), ROUTE_TYPE(SFMATRIX3D), ROUTE_TYPE(SFMATRIX4F), ROUTE_TYPE(SFMATRIX4D),
    ROUTE_TYPE(MFMATRIX3F), ROUTE_TYPE(MFMATRIX3D), ROUTE_TYPE(MFMATRIX4F), ROUTE_TYPE(MFMATRIX4D),
    ROUTE_TYPE(MFIMAGE),
};
#undef ROUTE_TYPE

sulfur_status x3d_internal_emit_route_field(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,
    double timestamp,const struct x3d_event_value *value)
{
    if (!x3d_internal_active_scope(runtime,runtime->model->route_nodes[node].scope)) return SULFUR_STATUS_SUCCESS;
    for (uint32_t i = runtime->model->route_nodes[node].first_field; i != UINT32_MAX;
         i = runtime->model->route_fields[i].next) {
        if (runtime->fields[i].output != 0 && strcmp(runtime->model->route_fields[i].definition->name,name) == 0) {
            return sulfur_event_publish(runtime->events,runtime->fields[i].output,timestamp,value);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_receive_route(const sulfur_event_delivery *delivery,void *owner)
{
    const struct x3d_runtime_field *field = owner;
    sulfur_x3d_runtime *runtime = field->runtime;
    const struct x3d_route_field *definition = &runtime->model->route_fields[field->index];
    const uint32_t index = definition->node;
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    if (runtime->retiring_scripts || !x3d_internal_active_scope(runtime,node->scope)) return SULFUR_STATUS_SUCCESS;
    const char *name = definition->definition->name;
    const struct x3d_event_value *payload = delivery->payload;
    const double *values = payload->values != NULL ? payload->values : payload->scalar;
    sulfur_x3d_route_trace *trace = runtime->root->tracing && delivery->connection != 0 ?
        trace_connection(runtime->root,delivery->connection) : NULL;
    if (trace != NULL) {
        ++trace->deliveries;
        trace->timestamp = delivery->timestamp;
        trace->component_count = payload->count;
        memcpy(trace->value,values,(payload->count < 4 ? payload->count : 4)*sizeof(double));
        x3d_internal_copy_sensor_text(trace->text,sizeof(trace->text),payload->text);
    }
    bool accepted = true;
    const uint64_t previous_diagnostic = runtime->root->diagnostic_revision;
    sulfur_status status;
    if (node->kind == ROUTE_SCRIPT) {
        if (strcmp(name,"url") == 0 || (node->major >= 4 && strcmp(name,"load") == 0)) {
            status = strcmp(name,"url") == 0 ? x3d_internal_update_script_url(runtime,index,delivery->timestamp,payload) :
                x3d_internal_update_script_load(runtime,index,delivery->timestamp,values[0] != 0);
            if (status == SULFUR_STATUS_SUCCESS && field->output != 0)
                status = sulfur_event_publish(runtime->events,field->output,delivery->timestamp,payload);
            if (trace != NULL) trace->result = status;
            if (status != SULFUR_STATUS_SUCCESS)
                x3d_internal_runtime_diagnostic(runtime,index,SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,name,NULL,sulfur_status_string(status));
            return status;
        }
        x3d_script *script = runtime->nodes[index].script;
        status = SULFUR_STATUS_SUCCESS;
        if (x3d_script_available(script)) {
            sulfur_embed_value value = {0};
            status = x3d_internal_script_input_value(definition->definition->type,payload,runtime->nodes[index].script_access,&value);
            if (status == SULFUR_STATUS_SUCCESS)
                status = runtime->root->script_input_order >= UINT64_MAX-1 ? SULFUR_STATUS_INVALID_RANGE :
                    x3d_script_input(script,name,&value,delivery->timestamp,++runtime->root->script_input_order);
            sulfur_embed_value_release(&value);
            if (status != SULFUR_STATUS_SUCCESS)
                x3d_internal_report_script(runtime,index,SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,name,
                    x3d_internal_runtime_script_source(runtime,index)->file,sulfur_status_string(status));
        }
        if (trace != NULL) trace->result = status;
        return SULFUR_STATUS_SUCCESS;
    } else if (node->kind == ROUTE_PROTOTYPE) {
        if (field->prototype_output != 0) {
            status = sulfur_event_publish(runtime->events,field->prototype_output,delivery->timestamp,payload);
            accepted = false;
        } else status = SULFUR_STATUS_SUCCESS;
    } else if (strcmp(name,"streamIdentifier") == 0 && x3d_internal_token_in("StreamAudioSource StreamAudioDestination",node->node_type)) {
        status = x3d_internal_update_audio_stream(runtime,index,payload);
    } else if (definition->definition->type == SULFUR_X3D_MFNODE) {
        accepted = false;
        status = x3d_internal_update_group_children(runtime,index,name,delivery->timestamp,payload);
    } else if (strcmp(name,"set_bind") == 0) {
        status = x3d_internal_bind_route_node(runtime,index,values[0] != 0,delivery->timestamp);
    } else {
        switch (node->kind) {
        case ROUTE_IMAGE: status = x3d_internal_update_image_url(runtime,index,payload); break;
        case ROUTE_INLINE: status = x3d_internal_update_inline_input(runtime,index,name,delivery->timestamp,payload,&accepted); break;
        case ROUTE_SENSOR: status = x3d_internal_update_sensor_input(runtime,index,name,delivery->timestamp,payload); break;
        case ROUTE_BOOLEAN_FILTER:
            status = x3d_internal_emit_route_field(runtime,index,values[0] != 0 ? "inputTrue" : "inputFalse",delivery->timestamp,payload);
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_emit_route_field(runtime,index,"inputNegate",delivery->timestamp,
                &(const struct x3d_event_value){.count = 1,.scalar = {values[0] == 0}});
            break;
        case ROUTE_BOOLEAN_TOGGLE:
            status = SULFUR_STATUS_SUCCESS;
            if (strcmp(name, "toggle") == 0) {
                runtime->nodes[index].toggle = values[0] != 0;
            } else if (values[0] != 0) {
                runtime->nodes[index].toggle = !runtime->nodes[index].toggle;
                status = x3d_internal_emit_route_field(runtime, index, "toggle", delivery->timestamp,
                    &(const struct x3d_event_value){.count = 1, .scalar = {runtime->nodes[index].toggle}});
            }
            break;
        case ROUTE_TIME_TRIGGER:
            status = x3d_internal_emit_route_field(runtime,index,"triggerTime",delivery->timestamp,
                &(const struct x3d_event_value){.count = 1,.scalar = {delivery->timestamp}});
            break;
        case ROUTE_BOOLEAN_TRIGGER:
            status = x3d_internal_emit_route_field(runtime,index,"triggerTrue",delivery->timestamp,
                &(const struct x3d_event_value){.count = 1,.scalar = {1}});
            break;
        case ROUTE_INTEGER_TRIGGER:
            status = SULFUR_STATUS_SUCCESS;
            if (strcmp(name,"integerKey") == 0) runtime->nodes[index].integer_key = (int32_t)values[0];
            if (strcmp(name,"integerKey") == 0 || values[0] != 0)
                status = x3d_internal_emit_route_field(runtime,index,"triggerValue",delivery->timestamp,
                    &(const struct x3d_event_value){.count = 1,.scalar = {runtime->nodes[index].integer_key}});
            break;
        case ROUTE_INTEGER_SEQUENCE:
            status = x3d_internal_update_integer_sequence(runtime,index,name,delivery->timestamp,values,payload->count);
            break;
        case ROUTE_TIMER: status = x3d_internal_apply_time_input(runtime,index,name,values[0],&accepted); break;
        case ROUTE_AUDIO_CLIP:
            status = strcmp(name,"periodicWave") == 0 ? x3d_internal_update_periodic_wave(runtime,index,payload) :
                x3d_internal_token_in("buffer url",name) ? x3d_internal_replace_audio_clip(runtime,index,name,payload) :
                x3d_internal_update_audio_clip(runtime,index,name,values,delivery->timestamp,&accepted);
            break;
        case ROUTE_ACOUSTIC:
            status = x3d_internal_update_acoustic_properties(runtime,index,name,values[0],&accepted);
            break;
        case ROUTE_AUDIO_PROCESSOR:
            status = x3d_internal_update_audio_processor(runtime,index,name,payload,delivery->timestamp,&accepted);
            break;
        case ROUTE_SOUND: status = x3d_internal_update_sound(runtime,index,name,values,delivery->timestamp,&accepted); break;
        case ROUTE_INTERPOLATOR:
            status = strcmp(name,"set_fraction") == 0 ? x3d_internal_interpolate_route(runtime,index,delivery->timestamp,values) :
                x3d_internal_update_interpolator_route(runtime,index,strcmp(name,"key") == 0,values,payload->count);
            break;
        case ROUTE_TRANSFORM:
            if (strcmp(name,"motionsEnabled") == 0) {
                for (uint32_t i = 0; i < runtime->model->motion_count; ++i) {
                    const struct x3d_motion_association *entry = &runtime->model->motions[i];
                    if (entry->humanoid != index) continue;
                    struct x3d_motion_state *motion = &runtime->motions[i];
                    const bool enabled = entry->slot >= payload->count || values[entry->slot] != 0;
                    if (motion->associated != enabled) {
                        motion->associated = enabled;
                        motion->player.running = false;
                        motion->player.deadline = INFINITY;
                    }
                }
                status = SULFUR_STATUS_SUCCESS;
            } else status = x3d_internal_update_route_transform(runtime,index,name,values);
            break;
        case ROUTE_MOTION:
            accepted = strcmp(name,"frameIndex") != 0;
            status = x3d_internal_update_motion(runtime,index,name,delivery->timestamp,payload);
            break;
        case ROUTE_DISPLACER: status = x3d_internal_update_displacer(runtime,index,name,values,payload->count); break;
        case ROUTE_GROUP:
            status = strcmp(name,"axisOfRotation") == 0 ?
                sulfur_scene_instance_set_billboard_axis(runtime->instance,node->definition,
                    (sulfur_vec3f){(float)values[0],(float)values[1],(float)values[2]}) :
                sulfur_scene_instance_set_definition_visible(runtime->instance,node->definition,values[0] != 0);
            break;
        case ROUTE_MATERIAL: status = x3d_internal_update_route_material(runtime,index,name,values); break;
        case ROUTE_LIGHT: status = x3d_internal_update_route_light(runtime,index,name,values); break;
        case ROUTE_TEXTURE: status = x3d_internal_update_route_texture(runtime,index,name,values); break;
        case ROUTE_VIEW:
            status = strcmp(name,"fieldOfView") == 0 ?
                sulfur_scene_instance_set_definition_camera_fov(runtime->instance,node->definition,
                    (float)(node->angle_unit*values[0])) : x3d_internal_update_route_transform(runtime,index,name,values);
            break;
        case ROUTE_SWITCH: status = sulfur_scene_instance_set_switch(runtime->instance,node->definition,(int32_t)values[0]); break;
        case ROUTE_NAVIGATION: case ROUTE_BACKGROUND: case ROUTE_FOG:
            status = x3d_internal_update_route_atmosphere(runtime,index,name,payload); break;
        case ROUTE_COORDINATE: case ROUTE_NORMAL: case ROUTE_ELEVATION:
            status = x3d_internal_update_route_geometry(runtime,node,values,payload->count); break;
        case ROUTE_INDEX:
            status = x3d_internal_update_indexed_geometry(runtime,index,values,payload->count,false); break;
        case ROUTE_TEXT:
            status = x3d_internal_update_route_text(runtime,index,payload); break;
        case ROUTE_EXTRUSION:
            status = x3d_internal_update_extrusion(runtime,index,name,values,payload->count); break;
        default: status = SULFUR_STATUS_UNSUPPORTED; break;
        }
    }
    if (trace != NULL) trace->result = status;
    if (status != SULFUR_STATUS_SUCCESS && previous_diagnostic == runtime->root->diagnostic_revision)
        x3d_internal_runtime_diagnostic(runtime,index,SULFUR_X3D_DIAGNOSTIC_RUNTIME_UPDATE,name,NULL,sulfur_status_string(status));
    if (delivery->connection != 0 && (status == SULFUR_STATUS_INVALID_ARGUMENT ||
        status == SULFUR_STATUS_INVALID_RANGE || status == SULFUR_STATUS_UNSUPPORTED)) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (status == SULFUR_STATUS_SUCCESS && accepted && definition->definition->access == SULFUR_X3D_INPUT_OUTPUT) {
        return x3d_internal_emit_route_field(runtime,index,name,delivery->timestamp,payload);
    }
    return status;
}

uint32_t sulfur_x3d_route_count(const sulfur_x3d *model)
{
    return model != NULL ? model->route_count : 0;
}

const sulfur_x3d_route_information *sulfur_x3d_get_route(const sulfur_x3d *model,uint32_t index)
{
    return index < sulfur_x3d_route_count(model) ? &model->routes[index].info : NULL;
}

sulfur_status x3d_internal_route_endpoint(sulfur_x3d_runtime *runtime,uint32_t index,bool output,sulfur_event_endpoint *out)
{
    struct x3d_runtime_field *field = &runtime->fields[index];
    const sulfur_x3d_field_definition *definition = runtime->model->route_fields[index].definition;
    sulfur_event_endpoint *endpoint = output ? &field->output : &field->input;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (*endpoint == 0) {
        const uint32_t node = runtime->model->route_fields[index].node;
        const uint32_t native = runtime->model->route_nodes[node].definition;
        const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
        const bool staged = runtime->mapped_model != NULL && runtime->scope_base >= runtime->root->next_scope;
        if (!staged && native != UINT32_MAX && sulfur_scene_get_definition(asset->native_scene,native) == NULL)
            return SULFUR_STATUS_INVALID_ARGUMENT;
        field->runtime = runtime;
        field->index = index;
        status = sulfur_event_endpoint_add(runtime->events,&(const sulfur_event_endpoint_description){
            &x3d_internal_route_payload_types[definition->type],output ? SULFUR_EVENT_OUTPUT : SULFUR_EVENT_INPUT,
            output ? NULL : x3d_internal_receive_route,field},endpoint);
    }
    *out = *endpoint;
    return status;
}

uint32_t x3d_internal_runtime_route_field(const sulfur_x3d_runtime *runtime,const struct x3d_route_node *node,
    const char *name,bool output)
{
    const bool custom = node->kind == ROUTE_PROTOTYPE || node->kind == ROUTE_SCRIPT;
    const sulfur_x3d_field_definition *type = custom ? NULL :
        sulfur_x3d_resolve_event_field(node->node_type,name,node->major,output);
    uint32_t alias = UINT32_MAX;
    for (uint32_t field = node->first_field; field != UINT32_MAX; field = runtime->model->route_fields[field].next) {
        const sulfur_x3d_field_definition *definition = runtime->model->route_fields[field].definition;
        if (type == definition) return field;
        if (!custom) continue;
        if (strcmp(definition->name,name) == 0) return x3d_internal_route_access(definition,output) ? field : UINT32_MAX;
        if (route_alias(definition,name,output)) alias = field;
    }
    return alias;
}

const sulfur_x3d_route_information *sulfur_x3d_runtime_route(const sulfur_x3d_runtime *runtime,uint32_t index)
{
    return runtime != NULL && index < runtime->model->route_count ? &runtime->routes[index].info : NULL;
}

static void prepare_script_cascade(void *user)
{
    struct prepare_script_cascade *request = user;
    request->pending = x3d_internal_request_scripts_prepare(request->runtime,request->time);
}

sulfur_status x3d_internal_dispatch_routes(sulfur_x3d_runtime *runtime)
{
    sulfur_x3d_runtime *root = runtime->root;
    size_t count = 0, pending;
    do {
        size_t limit = 256;
        if (root->script_config.worker_path != NULL) {
            struct prepare_script_cascade request = {.runtime = root};
            size_t same_cascade;
            sulfur_event_cascade *cascade = sulfur_event_capture_pending_cascade(runtime->events,&request.time,&same_cascade);
            if (cascade == NULL) return SULFUR_STATUS_SUCCESS;
            if (root->shutting_down_scripts || sulfur_x3d_runtime_scripts_initializing(root) ||
                x3d_internal_script_callbacks_pending(root,0,true) || x3d_internal_script_cascade_time(root) < request.time)
                request.pending = true;
            else if (sulfur_x3d_runtime_scripts_prepares_events(root))
                sulfur_event_in_cascade(runtime->events,cascade,prepare_script_cascade,&request);
            sulfur_event_release_cascade(runtime->events,cascade);
            if (request.pending) return SULFUR_STATUS_SUCCESS;
            if (same_cascade < limit) limit = same_cascade;
        }
        size_t dispatched;
        const sulfur_status status = sulfur_event_dispatch(runtime->events,limit,&dispatched);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        count += dispatched;
        sulfur_event_pending(runtime->events,&pending,NULL);
    } while (pending != 0 && count < 16*X3D_ROUTE_LIMIT);
    return pending == 0 ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

static sulfur_status send_runtime_value(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    const char *name,sulfur_x3d_field_type type,const struct x3d_event_value *value)
{
    runtime = x3d_internal_runtime_in_scope(runtime,target.scope);
    if (runtime == NULL || !runtime->root->initialized || runtime->root->stepping || name == NULL || target.source_node == UINT32_MAX)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_x3d_runtime *root = runtime->root;
    target.scope -= runtime->scope_base;
    if (!x3d_internal_active_scope(runtime,target.scope)) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (uint32_t index = 0; index < runtime->model->node_count; ++index) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[index];
        if (node->scope != target.scope || node->source != target.source_node) continue;
        const uint32_t i = x3d_internal_runtime_route_field(runtime,node,name,false);
        if (i != UINT32_MAX && runtime->model->route_fields[i].definition->type == type) {
            sulfur_event_endpoint input;
            sulfur_status status = x3d_internal_route_endpoint(runtime,i,false,&input);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_send(runtime->events,input,root->time,value);
            return x3d_internal_interactive_finish(root,root->time,status);
        }
        break;
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_x3d_runtime_send_nodes(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    const char *field,sulfur_x3d_field_type type,const sulfur_x3d_node_ref *nodes,size_t count)
{
    if (runtime == NULL || (count != 0 && nodes == NULL) || count > X3D_HIERARCHY_REFERENCES ||
        (type != SULFUR_X3D_MFNODE && (type != SULFUR_X3D_SFNODE || count > 1))) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_x3d_runtime *owner = x3d_internal_runtime_in_scope(runtime,target.scope);
    if (owner == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const uint32_t scope = target.scope-owner->scope_base;
    uint32_t definitions[X3D_HIERARCHY_REFERENCES];
    for (size_t i = 0; i < count; ++i) {
        if (nodes[i].scope != target.scope || nodes[i].source_node == UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
        uint32_t id = 0;
        for (; id < owner->model->definition_ref_count; ++id) {
            const sulfur_x3d_node_ref ref = owner->model->definition_refs[id].node;
            if (ref.scope == scope && ref.source_node == nodes[i].source_node) break;
        }
        const uint32_t definition = id+owner->mapping.definition;
        if (!x3d_internal_definition_reference(owner,definition,scope)) return SULFUR_STATUS_INVALID_ARGUMENT;
        definitions[i] = definition;
    }
    return send_runtime_value(runtime,target,field,type,&(const struct x3d_event_value){.nodes = definitions,.count = count});
}

sulfur_status sulfur_x3d_runtime_send_strings(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    const char *field,sulfur_x3d_field_type type,const char *const *strings,size_t count)
{
    if ((count != 0 && strings == NULL) || count > X3D_URL_COUNT ||
        (type != SULFUR_X3D_MFSTRING && (type != SULFUR_X3D_SFSTRING || count != 1))) return SULFUR_STATUS_INVALID_ARGUMENT;
    char packed[X3D_URL_BYTES];
    size_t bytes = 0;
    for (size_t i = 0; i < count; ++i) {
        if (strings[i] == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        const size_t length = strnlen(strings[i],sizeof(packed)-bytes);
        if (length == sizeof(packed)-bytes) return SULFUR_STATUS_INVALID_RANGE;
        memcpy(packed+bytes,strings[i],length+1);
        bytes += length+1;
    }
    const struct x3d_event_value value = type == SULFUR_X3D_SFSTRING ? (struct x3d_event_value){.text = packed} :
        (struct x3d_event_value){.strings = packed,.count = count,.bytes = bytes};
    return send_runtime_value(runtime,target,field,type,&value);
}

sulfur_status sulfur_x3d_runtime_send(sulfur_x3d_runtime *runtime,uint32_t scope,uint32_t source_node,
    const char *name,sulfur_x3d_field_type type,const double *components,size_t count)
{
    if (runtime == NULL || !runtime->initialized || runtime->stepping || name == NULL ||
        (count != 0 && components == NULL) || count > 1048576U*3U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool multiple, integer, color;
    unsigned tuple = x3d_numeric_field_shape(type,&multiple,&integer,&color);
    const bool boolean = type == SULFUR_X3D_SFBOOL || type == SULFUR_X3D_MFBOOL;
    if (boolean) {
        tuple = 1;
        multiple = type == SULFUR_X3D_MFBOOL;
    }
    if (tuple == 0 || (multiple ? count % tuple != 0 : count != tuple))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    struct x3d_event_value value = {.count = count};
    for (size_t i = 0; i < count; ++i) {
        const double component = components[i];
        if (!isfinite(component) || (boolean && component != 0 && component != 1) ||
            (integer && (component < INT32_MIN || component > INT32_MAX || trunc(component) != component)) ||
            (color && (component < 0 || component > 1))) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (i < 4) value.scalar[i] = component;
    }
    if (count > 4) value.values = components;
    return send_runtime_value(runtime,(sulfur_x3d_node_ref){scope,source_node},name,type,&value);
}

void sulfur_x3d_runtime_trace(sulfur_x3d_runtime *runtime,bool enabled)
{
    if (runtime != NULL) runtime->tracing = enabled;
}

const sulfur_x3d_route_trace *sulfur_x3d_runtime_get_trace(const sulfur_x3d_runtime *runtime,uint32_t index)
{
    return runtime != NULL && runtime->tracing && runtime->trace != NULL && index < runtime->model->route_count ?
        &runtime->trace[index] : NULL;
}
