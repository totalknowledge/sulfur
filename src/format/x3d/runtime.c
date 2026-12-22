#define _GNU_SOURCE
#include "x3d_internal.h"

static sulfur_scene_bindable_kind route_bindable(enum x3d_route_node_kind kind)
{
    switch (kind) {
    case ROUTE_VIEW: return SULFUR_SCENE_BIND_VIEWPOINT;
    case ROUTE_NAVIGATION: return SULFUR_SCENE_BIND_NAVIGATION;
    case ROUTE_BACKGROUND: return SULFUR_SCENE_BIND_BACKGROUND;
    default: return SULFUR_SCENE_BIND_FOG;
    }
}

sulfur_status x3d_internal_bind_route_node(sulfur_x3d_runtime *runtime,uint32_t index,bool bind,double timestamp)
{
    const enum x3d_route_node_kind node_kind = runtime->model->route_nodes[index].kind;
    const sulfur_scene_bindable_kind kind = route_bindable(node_kind);
    const uint32_t before = sulfur_scene_instance_binding(runtime->instance,kind).occurrence;
    const uint32_t occurrence = runtime->nodes[index].occurrence;
    if (occurrence == UINT32_MAX) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = sulfur_scene_instance_update_at(runtime->instance,timestamp);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = kind == SULFUR_SCENE_BIND_VIEWPOINT && bind ?
        sulfur_scene_instance_bind_viewpoint(runtime->instance,occurrence,runtime->root->aspect,SULFUR_SCENE_CAMERA_TELEPORT,timestamp,0) :
        sulfur_scene_instance_bind(runtime->instance,kind,occurrence,bind,timestamp);
    const uint32_t after = sulfur_scene_instance_binding(runtime->instance,kind).occurrence;
    if (status != SULFUR_STATUS_SUCCESS || before == after) return status;
    for (uint32_t i = 0; i < runtime->model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t candidate = runtime->nodes[i].occurrence;
        if (candidate == UINT32_MAX || (candidate != before && candidate != after)) continue;
        status = x3d_internal_emit_route_field(runtime,i,"isBound",timestamp,
            &(const struct x3d_event_value){.count = 1,.scalar = {candidate == after}});
        if (status == SULFUR_STATUS_SUCCESS && candidate == after) {
            status = x3d_internal_emit_route_field(runtime,i,"bindTime",timestamp,
                &(const struct x3d_event_value){.count = 1,.scalar = {timestamp}});
        }
    }
    return status;
}

bool x3d_internal_definition_reference(const sulfur_x3d_runtime *runtime,uint32_t definition,uint32_t scope)
{
    const sulfur_x3d *model = runtime->model;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    const uint32_t local = definition-runtime->mapping.definition;
    return local < model->definition_ref_count && model->definition_refs[local].node.scope == scope &&
        model->definition_refs[local].node.source_node != UINT32_MAX &&
        sulfur_scene_get_definition(asset->native_scene,definition) != NULL;
}

static bool audio_feedback_target(const sulfur_x3d_runtime *runtime,uint32_t parent,uint32_t child)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    for (uint32_t occurrence = sulfur_scene_next_occurrence(asset,parent,UINT32_MAX); occurrence != UINT32_MAX;
        occurrence = sulfur_scene_next_occurrence(asset,parent,occurrence)) {
        bool delayed = false;
        for (uint32_t p = occurrence; p != UINT32_MAX; p = sulfur_scene_instance_parent(runtime->instance,p)) {
            uint32_t definition;
            if (sulfur_scene_get_occurrence_definition(asset,p,&definition) != SULFUR_STATUS_SUCCESS) break;
            uint32_t group = x3d_internal_runtime_sound(runtime,definition);
            if (group == UINT32_MAX || runtime->sounds[group].processor.kind == 0) break;
            delayed |= runtime->sounds[group].processor.kind == SULFUR_AUDIO_NODE_DELAY;
            if (definition == child && delayed) return true;
        }
    }
    return false;
}

sulfur_status x3d_internal_update_group_children(sulfur_x3d_runtime *runtime,uint32_t index,const char *field,double time,
    const struct x3d_event_value *payload)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    const bool audio = node->kind == ROUTE_AUDIO_PROCESSOR || node->kind == ROUTE_SOUND;
    if ((!x3d_internal_grouping_node(node->node_type) && !audio) || payload->count > X3D_HIERARCHY_REFERENCES ||
        sulfur_scene_get_definition(asset->native_scene,node->definition) == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const bool joint = strcmp(node->node_type,"HAnimJoint") == 0;
    for (size_t i = 0; i < payload->count; ++i) {
        if (!x3d_internal_definition_reference(runtime,payload->nodes[i],node->scope)) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (audio && x3d_internal_runtime_clip(runtime,payload->nodes[i]) == UINT32_MAX &&
            x3d_internal_runtime_sound(runtime,payload->nodes[i]) == UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (joint && !sulfur_scene_get_definition(asset->native_scene,payload->nodes[i])->joint &&
            !runtime->model->definition_refs[payload->nodes[i]-runtime->mapping.definition].hanim_segment) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const sulfur_scene_child_edit edit = strcmp(field,"addChildren") == 0 ? SULFUR_SCENE_CHILD_ADD :
        strcmp(field,"removeChildren") == 0 ? SULFUR_SCENE_CHILD_REMOVE : SULFUR_SCENE_CHILD_REPLACE;
    uint32_t children[X3D_HIERARCHY_REFERENCES], used;
    uint32_t ordinary[X3D_HIERARCHY_REFERENCES], feedback[SULFUR_AUDIO_MAX_CHANNELS];
    uint32_t ordinary_count = 0, feedback_count = 0;
    const uint32_t group = audio ? x3d_internal_runtime_sound(runtime,node->definition) : UINT32_MAX;
    struct x3d_audio_processor *processor = group != UINT32_MAX ? &runtime->sounds[group].processor : NULL;
    const bool replacing_inputs = processor != NULL && strcmp(field,"children") == 0;
    const uint32_t *inputs = payload->nodes;
    uint32_t input_count = (uint32_t)payload->count;
    uint32_t *new_feedback = NULL;
    if (replacing_inputs) {
        if (processor->kind == SULFUR_AUDIO_NODE_CHANNEL_MERGER && input_count > SULFUR_AUDIO_MAX_CHANNELS)
            return SULFUR_STATUS_INVALID_RANGE;
        for (uint32_t i = 0; i < input_count; ++i) {
            if (processor->kind != 0 && processor->kind != SULFUR_AUDIO_NODE_CHANNEL_MERGER &&
                audio_feedback_target(runtime,node->definition,inputs[i])) {
                if (feedback_count == SULFUR_AUDIO_MAX_CHANNELS) return SULFUR_STATUS_INVALID_RANGE;
                feedback[feedback_count++] = inputs[i]-runtime->mapping.definition;
            } else ordinary[ordinary_count++] = inputs[i];
        }
        if (feedback_count != 0) {
            new_feedback = malloc(feedback_count*sizeof(*new_feedback));
            if (new_feedback == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            memcpy(new_feedback,feedback,feedback_count*sizeof(*new_feedback));
        }
    }
    bool changed;
    const sulfur_status status = sulfur_scene_instance_edit_child_set(runtime->instance,node->definition,edit,
        replacing_inputs ? ordinary : inputs,replacing_inputs ? ordinary_count : input_count,
        children,X3D_HIERARCHY_REFERENCES,&used,&changed);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(new_feedback);
        return status;
    }
    if (replacing_inputs) {
        const bool feedback_changed = feedback_count != processor->feedback_count ||
            (feedback_count != 0 && memcmp(feedback,processor->feedback_inputs,feedback_count*sizeof(*feedback)) != 0);
        const struct x3d_audio_processor *authored = &runtime->model->sounds[group].processor;
        if (processor->feedback_inputs != authored->feedback_inputs) free(processor->feedback_inputs);
        processor->feedback_inputs = new_feedback;
        processor->feedback_count = feedback_count;
        processor->input_count = used+feedback_count;
        if (feedback_changed) {
            runtime->voices_prepared = false;
            changed = true;
        }
        if (changed) return x3d_internal_emit_route_field(runtime,index,"children",time,payload);
    }
    if (!changed) return SULFUR_STATUS_SUCCESS;
    uint32_t out = 0;
    for (uint32_t i = 0; i < used; ++i) {
        if (x3d_internal_definition_reference(runtime,children[i],node->scope)) children[out++] = children[i];
    }
    return x3d_internal_emit_route_field(runtime,index,"children",time,&(const struct x3d_event_value){.nodes = children,.count = out});
}

void sulfur_x3d_runtime_destroy(sulfur_x3d_runtime *runtime)
{
    if (runtime != NULL) {
        for (uint32_t i = 0; runtime->nodes != NULL && i < runtime->model->node_count; ++i) {
            struct x3d_runtime_node *state = &runtime->nodes[i];
            x3d_internal_destroy_script_state(state);
            x3d_internal_cancel_script_job(state);
            x3d_internal_release_script_sources(state->script_override);
            x3d_internal_release_script_sources(state->script_next);
            free(state->script_urls);
            sulfur_embed_value_release(&state->script_state);
            runtime->root->script_replacement_bytes -= state->script_source_bytes+state->script_next_bytes+state->script_url_bytes;
        }
        if (runtime->root != runtime && runtime->events != NULL && runtime->fields != NULL) {
            for (uint32_t i = 0; i < runtime->model->field_count; ++i) {
                const struct x3d_runtime_field *field = &runtime->fields[i];
                if (field->input != 0) (void)sulfur_event_endpoint_remove(runtime->events,field->input);
                if (field->output != 0) (void)sulfur_event_endpoint_remove(runtime->events,field->output);
                if (field->prototype_input != 0) (void)sulfur_event_endpoint_remove(runtime->events,field->prototype_input);
                if (field->prototype_output != 0) (void)sulfur_event_endpoint_remove(runtime->events,field->prototype_output);
            }
        }
        for (uint32_t i = 0; i < runtime->interactive_count; ++i) {
            struct x3d_runtime_sensor *sensor = runtime->nodes[runtime->interactive_nodes[i]].interactive;
            free(sensor->entered);
            free(sensor);
        }
        for (uint32_t i = 0; i < runtime->inline_count; ++i) {
            struct x3d_runtime_inline *state = runtime->nodes[runtime->inline_nodes[i]].inline_state;
            x3d_internal_cancel_inline_job(state);
            sulfur_x3d_runtime_destroy(state->mounted);
            sulfur_x3d_runtime_destroy(state->retiring);
            free(state->urls);
            free(state);
        }
        x3d_internal_release_voices(runtime);
        if (runtime->root->pending_anchor.runtime == runtime) runtime->root->pending_anchor.pending = false;
        for (uint32_t i = 0; runtime->sounds != NULL && i < runtime->model->sound_count; ++i) {
            sulfur_audio_resource_destroy(runtime->sounds[i].processor.impulse);
            if (runtime->sounds[i].processor.feedback_inputs != runtime->model->sounds[i].processor.feedback_inputs)
                free(runtime->sounds[i].processor.feedback_inputs);
            if (runtime->sounds[i].identifiers.values != runtime->model->sounds[i].identifiers.values)
                x3d_internal_destroy_stream_identifiers(&runtime->sounds[i].identifiers);
        }
        for (uint32_t i = 0; runtime->clips != NULL && i < runtime->model->audio_clip_count; ++i) {
            if (runtime->clips[i].identifiers.values != runtime->model->audio_clips[i].identifiers.values)
                x3d_internal_destroy_stream_identifiers(&runtime->clips[i].identifiers);
            sulfur_audio_resource_destroy(runtime->clips[i].replacement.resource);
            free(runtime->clips[i].replacement.encoded);
        }
        free(runtime->sounds);
        free(runtime->clips);
        if (runtime->root == runtime && runtime->audio != NULL) {
            x3d_internal_release_audio_output(runtime);
        }
        if (runtime->root == runtime) sulfur_event_context_destroy(runtime->events);
        free(runtime->fields);
        free(runtime->inline_nodes);
        free(runtime->sensor_occurrences);
        free(runtime->region_events);
        free(runtime->region_spans);
        free(runtime->interactive_nodes);
        for (uint32_t i = 0; runtime->nodes != NULL && i < runtime->model->node_count; ++i) {
            x3d_internal_cancel_texture_job(&runtime->nodes[i]);
            free(runtime->nodes[i].sequence[0]);
            free(runtime->nodes[i].sequence[1]);
            const sulfur_x3d_field *points = &runtime->nodes[i].edited_points;
            const sulfur_x3d_field *indices = &runtime->nodes[i].edited_indices;
            runtime->root->indexed_edit_bytes -= points->count*3*sizeof(double) + indices->count*sizeof(int32_t);
            free((void *)points->value.numbers);
            free((void *)indices->value.integers);
            runtime->root->text_edit_bytes -= runtime->nodes[i].edited_text_bytes;
            free(runtime->nodes[i].edited_text);
            x3d_internal_destroy_extrusion(runtime->nodes[i].extrusion);
            free(runtime->nodes[i].displacer_indices);
            free(runtime->nodes[i].displacements);
            struct x3d_motion *edited = runtime->nodes[i].edited_motion;
            if (edited != NULL) runtime->root->motion_edit_bytes -= edited->bytes;
            x3d_internal_release_motion(edited);
            free(runtime->nodes[i].motion_description);
        }
        free(runtime->nodes);
        free(runtime->motions);
        free(runtime->trace);
        free(runtime->routes);
        free(runtime->timer_nodes);
        free(runtime->vertices);
        free(runtime->normals);
        if (runtime->interpolation != NULL) x3d_internal_release_x3d_interpolation(runtime->interpolation);
        if (runtime->mapped_model != NULL) {
            free(runtime->mapped_model->route_nodes);
            free(runtime->mapped_model);
        }
        free(runtime->mapped_targets);
        x3d_internal_release_inline_budget(runtime->inline_budget);
        free(runtime->inline_ancestors);
        if (runtime->root == runtime) {
            free(runtime->runtime_diagnostics);
            free((void *)runtime->script_config.worker_path);
            sulfur_execution_policy_destroy((sulfur_execution_policy *)runtime->script_config.policy);
            free((void *)runtime->script_config.resources);
        }
        if (runtime->account_inline) {
            runtime->root->inline_nodes_retained -= runtime->retained_model->composed_nodes;
            runtime->root->inline_scopes_retained -= runtime->retained_model->route_scope_count;
            for (unsigned i = 0; i < 3; ++i) {
                runtime->root->inline_retained[i] -= runtime->retained_model->retained_bytes[i];
            }
        }
        sulfur_x3d_destroy(runtime->retained_model);
        free(runtime);
    }
}

sulfur_status x3d_internal_create_runtime(const sulfur_x3d *model,sulfur_scene_instance *instance,
    sulfur_x3d_runtime *root,sulfur_scene_subscene_mapping mapping,sulfur_x3d_runtime **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (model == NULL || instance == NULL || (root == NULL && sulfur_scene_instance_get_source_asset(instance) != model->asset)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_x3d_runtime *runtime = calloc(1,sizeof(*runtime));
    if (runtime == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    runtime->retained_model = (sulfur_x3d *)model;
    atomic_fetch_add_explicit(&runtime->retained_model->references, 1, memory_order_relaxed);
    runtime->model = model;
    runtime->instance = instance;
    runtime->root = root != NULL ? root : runtime;
    runtime->next_scope = model->route_scope_count;
    runtime->mapping = mapping;
    if (root == NULL) {
        struct x3d_inline_budget *budget = malloc(sizeof(*budget));
        if (budget == NULL) {
            sulfur_x3d_runtime_destroy(runtime);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        atomic_init(&budget->references,1);
        atomic_init(&budget->script_jobs,0);
        atomic_init(&budget->image_bytes,0);
        budget->max_image_bytes = model->composition_limits.max_image_bytes;
        budget->max_requests = model->composition_limits.max_requests;
        budget->max_transfer = model->composition_limits.max_transfer_bytes;
        const sulfur_status transfer_status = sulfur_asset_transfer_budget_create(
            (sulfur_asset_transfer_usage){budget->max_requests,budget->max_transfer},
            (sulfur_asset_transfer_usage){model->requests,model->transferred},&budget->transfer);
        if (transfer_status != SULFUR_STATUS_SUCCESS) {
            free(budget);
            sulfur_x3d_runtime_destroy(runtime);
            return transfer_status;
        }
        runtime->inline_budget = budget;
        runtime->inline_nodes_retained = model->composed_nodes;
        runtime->inline_scopes_retained = model->route_scope_count;
    }
    if (root != NULL) {
        size_t total_targets = 0;
        for (uint32_t i = 0; i < model->node_count; ++i) total_targets += model->route_nodes[i].target_count;
        sulfur_x3d *mapped = malloc(sizeof(*mapped));
        struct x3d_route_node *nodes = model->node_count != 0 ? malloc(model->node_count*sizeof(*nodes)) : NULL;
        uint32_t *targets = total_targets != 0 ? malloc(total_targets*sizeof(*targets)) : NULL;
        if (mapped == NULL || (model->node_count != 0 && nodes == NULL) || (total_targets != 0 && targets == NULL)) {
            free(mapped);
            free(nodes);
            free(targets);
            sulfur_x3d_runtime_destroy(runtime);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *mapped = *model;
        mapped->route_nodes = nodes;
        runtime->model = runtime->mapped_model = mapped;
        runtime->mapped_targets = targets;
        runtime->scope_base = root->next_scope;
        for (uint32_t i = 0; i < model->node_count; ++i) {
            nodes[i] = model->route_nodes[i];
            if (nodes[i].definition != UINT32_MAX) nodes[i].definition += mapping.definition;
            if (nodes[i].generated_mesh_index != UINT32_MAX) nodes[i].generated_mesh_index += mapping.mesh;
            if (nodes[i].target_count == 0) continue;
            nodes[i].targets = targets;
            for (uint32_t j = 0; j < nodes[i].target_count; ++j) *targets++ = model->route_nodes[i].targets[j]+mapping.definition;
        }
        if (model->interpolator_count != 0) {
            runtime->interpolation = calloc(1,sizeof(*runtime->interpolation)+
                model->interpolator_count*sizeof(*runtime->interpolation->states));
            if (runtime->interpolation == NULL) {
                sulfur_x3d_runtime_destroy(runtime);
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            runtime->interpolation->count = model->interpolator_count;
        }
        model = mapped;
    }
    memcpy(runtime->inline_retained,model->retained_bytes,sizeof(runtime->inline_retained));
    runtime->keyboard = UINT32_MAX;
    runtime->structure_revision = sulfur_scene_instance_structure_revision(instance);
    const sulfur_event_configuration config = {.queue_capacity = 2*X3D_ROUTE_LIMIT,.endpoint_limit = 2*X3D_ROUTE_TARGET_LIMIT,
        .connection_limit = X3D_ROUTE_LIMIT,.cascade_limit = 2*X3D_ROUTE_LIMIT,
        .once_per_timestamp = true,.ordered_connected = true};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (root == NULL) status = sulfur_event_context_create(&config,&runtime->events);
    else runtime->events = root->events;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_time_sensors_prepare(instance,&runtime->sensor_count);
    if (status == SULFUR_STATUS_SUCCESS && runtime->sensor_count != 0) {
        runtime->timer_nodes = malloc(runtime->sensor_count*sizeof(*runtime->timer_nodes));
        if (runtime->timer_nodes == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else for (uint32_t i = 0; i < runtime->sensor_count; ++i) runtime->timer_nodes[i] = UINT32_MAX;
    }
    if (status == SULFUR_STATUS_SUCCESS && model->node_count != 0) {
        if (model->field_count != 0) runtime->fields = calloc(model->field_count,sizeof(*runtime->fields));
        runtime->nodes = calloc(model->node_count,sizeof(*runtime->nodes));
        runtime->interactive_nodes = malloc(model->node_count*sizeof(*runtime->interactive_nodes));
        runtime->inline_nodes = malloc(model->node_count*sizeof(*runtime->inline_nodes));
        if ((model->field_count != 0 && runtime->fields == NULL) ||
            runtime->nodes == NULL || runtime->interactive_nodes == NULL || runtime->inline_nodes == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && model->motion_count != 0) {
        runtime->motions = calloc(model->motion_count,sizeof(*runtime->motions));
        if (runtime->motions == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else for (uint32_t i = 0; i < model->motion_count; ++i) {
            const struct x3d_motion_association *entry = &model->motions[i];
            x3d_internal_initialize_motion_state(&runtime->motions[i],model->route_nodes[entry->motion_node].motion,entry->enabled);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && model->sound_count != 0) {
        runtime->sounds = malloc(model->sound_count*sizeof(*runtime->sounds));
        if (runtime->sounds == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else memcpy(runtime->sounds,model->sounds,model->sound_count*sizeof(*runtime->sounds));
    }
    if (status == SULFUR_STATUS_SUCCESS && model->audio_clip_count != 0) {
        runtime->clips = malloc(model->audio_clip_count*sizeof(*runtime->clips));
        if (runtime->clips == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else for (uint32_t i = 0; i < model->audio_clip_count; ++i) {
            const struct x3d_audio_clip *clip = &model->audio_clips[i];
            runtime->clips[i] = (struct x3d_runtime_clip){.pitch = clip->pitch,.gain = clip->gain,.loop = clip->loop,
                .detune = clip->detune,.frequency = clip->frequency,.position = clip->position,
                .orientation = clip->orientation,.track_view = clip->track_view,.doppler = clip->doppler,
                .identifiers = clip->identifiers,.waveform_clip = i};
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && model->route_count != 0) {
        runtime->trace = calloc(model->route_count,sizeof(*runtime->trace));
        runtime->routes = calloc(model->route_count,sizeof(*runtime->routes));
        if (runtime->trace == NULL || runtime->routes == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_route_node *node = &model->route_nodes[i];
        const sulfur_scene_node *definition = sulfur_scene_get_definition(model->scene,node->definition-mapping.definition);
        struct x3d_runtime_node *state = &runtime->nodes[i];
        *state = (struct x3d_runtime_node){.transform = node->transform,.texture = node->texture,.sensor = UINT32_MAX,
            .integer_key = node->integer_key,.toggle = node->toggle,.script_loading_enabled = node->script_load,
            .visible = node->visible,.rotation_baseline = node->transform.rotation,
            .occurrence = sulfur_scene_next_occurrence(sulfur_scene_instance_get_asset(instance),node->definition,UINT32_MAX)};
        if (definition != NULL) {
            state->navigation = definition->navigation;
            state->fog = definition->fog;
        }
        if (node->sensor != NULL) {
            struct x3d_runtime_sensor *sensor = calloc(1,sizeof(*sensor));
            if (sensor == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
                break;
            }
            state->interactive = sensor;
            sensor->index = runtime->interactive_count;
            runtime->interactive_nodes[runtime->interactive_count++] = i;
            sensor->config = *node->sensor;
            if (sensor->config.target != UINT32_MAX) sensor->config.target += mapping.definition;
            sensor->info = (sulfur_x3d_sensor_information){.node_type = node->node_type,.scope = node->scope,
                .source_node = node->source,.occurrence = state->occurrence,.enabled = node->sensor->enabled};
            snprintf(sensor->info.description,sizeof(sensor->info.description),"%s",sensor->config.description);
            sensor->first = runtime->occurrence_count;
            sensor->selected = UINT32_MAX;
            for (uint32_t o = state->occurrence; o != UINT32_MAX; o = sulfur_scene_next_occurrence(sulfur_scene_instance_get_asset(instance),node->definition,o)) {
                if (runtime->occurrence_count == X3D_SENSOR_OCCURRENCE_LIMIT) {
                    status = SULFUR_STATUS_INVALID_RANGE;
                    break;
                }
                ++sensor->count;
                ++runtime->occurrence_count;
            }
            if (sensor->config.kind == SENSOR_STRING) {
                sensor->entered = calloc(X3D_SENSOR_TEXT_LIMIT+1,1);
                if (sensor->entered == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
            }
            if (x3d_internal_is_keyboard_sensor(sensor->config.kind) && sensor->config.enabled) {
                if (runtime->keyboard == UINT32_MAX) runtime->keyboard = i;
                else sensor->info.enabled = sensor->config.enabled = false;
            }
            runtime->has_environment |= x3d_internal_is_region_sensor(sensor->config.kind);
            runtime->has_pointer |= x3d_internal_is_pointing_sensor(sensor->config.kind);
        }
        if (node->kind == ROUTE_INLINE) {
            struct x3d_runtime_inline *inline_state = calloc(1,sizeof(*inline_state));
            if (inline_state == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
                break;
            }
            state->inline_state = inline_state;
            runtime->inline_nodes[runtime->inline_count++] = i;
            *inline_state = (struct x3d_runtime_inline){.load = node->inline_load,.loaded = node->inline_loaded,
                .url_count = node->inline_url_count,.bytes = node->inline_url_bytes,.started = NAN,.deadline = INFINITY,
                .interval = node->refresh_interval,.limit = node->refresh_limit,.preferred = node->inline_preferred,
                .status = node->inline_status};
            if (inline_state->bytes != 0) {
                inline_state->urls = malloc(inline_state->bytes);
                if (inline_state->urls == NULL) {
                    status = SULFUR_STATUS_ALLOCATION_FAILED;
                    break;
                }
                memcpy(inline_state->urls,node->inline_urls,inline_state->bytes);
            }
        }
        if ((node->kind == ROUTE_TIMER || node->kind == ROUTE_AUDIO_CLIP ||
            (node->kind == ROUTE_AUDIO_PROCESSOR && definition != NULL && definition->time_sensor != NULL)) &&
            state->occurrence != UINT32_MAX) {
            status = sulfur_time_sensor_find(instance,state->occurrence,&state->sensor);
            if (status == SULFUR_STATUS_SUCCESS) runtime->timer_nodes[state->sensor] = i;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && runtime->occurrence_count != 0) {
        runtime->sensor_occurrences = calloc(runtime->occurrence_count,sizeof(*runtime->sensor_occurrences));
        if (runtime->sensor_occurrences == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS && runtime->has_environment && runtime->occurrence_count != 0) {
        runtime->region_spans = malloc(runtime->occurrence_count*sizeof(*runtime->region_spans));
        runtime->region_events = malloc(3*runtime->occurrence_count*sizeof(*runtime->region_events));
        if (runtime->region_spans == NULL || runtime->region_events == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < runtime->interactive_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const uint32_t index = runtime->interactive_nodes[i];
        const struct x3d_route_node *node = &model->route_nodes[index];
        const struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
        uint32_t offset = sensor->first;
        for (uint32_t o = runtime->nodes[index].occurrence; o != UINT32_MAX; o = sulfur_scene_next_occurrence(sulfur_scene_instance_get_asset(instance),node->definition,o)) {
            runtime->sensor_occurrences[offset++].occurrence = o;
        }
        for (uint32_t f = node->first_field; f != UINT32_MAX && status == SULFUR_STATUS_SUCCESS; f = model->route_fields[f].next) {
            const sulfur_x3d_field_definition *definition = model->route_fields[f].definition;
            const sulfur_event_type *payload = &x3d_internal_route_payload_types[definition->type];
            struct x3d_runtime_field *field = &runtime->fields[f];
            field->index = f;
            field->runtime = runtime;
            status = sulfur_event_endpoint_add(runtime->events,
                &(const sulfur_event_endpoint_description){payload,SULFUR_EVENT_OUTPUT,NULL,field},&field->output);
            if (status == SULFUR_STATUS_SUCCESS && definition->access == SULFUR_X3D_INPUT_OUTPUT) {
                status = sulfur_event_endpoint_add(runtime->events,
                    &(const sulfur_event_endpoint_description){payload,SULFUR_EVENT_INPUT,x3d_internal_receive_route,field},&field->input);
            }
        }
    }
    for (uint32_t i = 0; i < model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_route_node *node = &model->route_nodes[i];
        const bool all_fields = node->kind == ROUTE_INLINE || node->kind == ROUTE_DISPLACER || node->kind == ROUTE_MOTION || x3d_internal_hanim_transform(node->node_type) ||
            strcmp(node->node_type,"HAnimSegment") == 0;
        if (!x3d_internal_grouping_node(node->node_type) && !all_fields) continue;
        for (uint32_t f = node->first_field; f != UINT32_MAX && status == SULFUR_STATUS_SUCCESS; f = model->route_fields[f].next) {
            const sulfur_x3d_field_definition *definition = model->route_fields[f].definition;
            if (definition->type != SULFUR_X3D_MFNODE && !all_fields) continue;
            const sulfur_event_type *payload = &x3d_internal_route_payload_types[definition->type];
            struct x3d_runtime_field *field = &runtime->fields[f];
            field->index = f;
            field->runtime = runtime;
            if (definition->access == SULFUR_X3D_INPUT_OUTPUT && field->output == 0) {
                status = sulfur_event_endpoint_add(runtime->events,
                    &(const sulfur_event_endpoint_description){payload,SULFUR_EVENT_OUTPUT,NULL,field},&field->output);
            }
            if (status == SULFUR_STATUS_SUCCESS && field->input == 0 && definition->access != SULFUR_X3D_OUTPUT_ONLY) {
                status = sulfur_event_endpoint_add(runtime->events,
                    &(const sulfur_event_endpoint_description){payload,SULFUR_EVENT_INPUT,x3d_internal_receive_route,field},&field->input);
            }
        }
    }
    for (uint32_t i = 0; i < model->route_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_route *route = &model->routes[i];
        runtime->routes[i].info = route->info;
        if (route->info.status != SULFUR_X3D_ROUTE_ACTIVE) continue;
        const sulfur_event_type *payload = &x3d_internal_route_payload_types[route->info.type];
        struct x3d_runtime_field *from = &runtime->fields[route->from], *to = &runtime->fields[route->to];
        from->runtime = to->runtime = runtime;
        from->index = route->from;
        to->index = route->to;
        if (from->output == 0) {
            status = sulfur_event_endpoint_add(runtime->events,
                &(const sulfur_event_endpoint_description){payload,SULFUR_EVENT_OUTPUT,NULL,from},&from->output);
        }
        if (status == SULFUR_STATUS_SUCCESS && to->input == 0) {
            status = sulfur_event_endpoint_add(runtime->events,
                &(const sulfur_event_endpoint_description){payload,SULFUR_EVENT_INPUT,x3d_internal_receive_route,to},&to->input);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            runtime->routes[i].from = from->output;
            runtime->routes[i].to = to->input;
            status = sulfur_event_connect(runtime->events,from->output,to->input,&runtime->routes[i].connection);
        }
    }
    for (uint32_t i = 0; i < model->proto_route_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_proto_route *route = &model->proto_routes[i];
        struct x3d_runtime_field *field = &runtime->fields[route->interface];
        field->runtime = runtime;
        field->index = route->interface;
        const sulfur_event_type *type = &x3d_internal_route_payload_types[model->route_fields[route->interface].definition->type];
        sulfur_event_endpoint endpoint;
        sulfur_event_connection connection;
        if (route->input) {
            if (field->prototype_output == 0) {
                status = sulfur_event_endpoint_add(runtime->events,&(const sulfur_event_endpoint_description){
                    type,SULFUR_EVENT_OUTPUT,NULL,field},&field->prototype_output);
            }
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_route_endpoint(runtime,route->interface,false,&endpoint);
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_route_endpoint(runtime,route->body,false,&endpoint);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_event_connect(runtime->events,field->prototype_output,endpoint,&connection);
        }
        if (route->output && status == SULFUR_STATUS_SUCCESS) {
            if (field->prototype_input == 0) {
                status = sulfur_event_endpoint_add(runtime->events,&(const sulfur_event_endpoint_description){
                    type,SULFUR_EVENT_INPUT,x3d_internal_receive_prototype_output,field},&field->prototype_input);
            }
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_route_endpoint(runtime,route->body,true,&endpoint);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_event_connect(runtime->events,endpoint,field->prototype_input,&connection);
        }
    }
    for (uint32_t i = 0; runtime->has_pointer && i < model->asset->mesh_count; ++i) {
        const sulfur_scene_mesh *mesh = &model->asset->meshes[i];
        if (mesh->skin != NULL || mesh->morph_count != 0) {
            runtime->pick_deformation = true;
            break;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_x3d_runtime_destroy(runtime);
    } else {
        *out = runtime;
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_create(const sulfur_x3d *model,sulfur_scene_instance *instance,sulfur_x3d_runtime **out)
{
    sulfur_status status = x3d_internal_create_runtime(model,instance,NULL,(sulfur_scene_subscene_mapping){0},out);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = x3d_internal_refresh_import_routes(*out);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_x3d_runtime_destroy(*out);
            *out = NULL;
        }
    }
    return status;
}

static sulfur_status refresh_runtime_topology(sulfur_x3d_runtime *runtime,double time)
{
    const uint64_t revision = sulfur_scene_instance_structure_revision(runtime->instance);
    if (runtime->structure_revision == revision) return SULFUR_STATUS_SUCCESS;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    uint32_t count, occurrences = 0;
    sulfur_status status = sulfur_time_sensors_prepare(runtime->instance,&count);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (count != runtime->sensor_count) {
        uint32_t *nodes = count != 0 ? realloc(runtime->timer_nodes,(size_t)count*sizeof(*nodes)) : NULL;
        if (count != 0 && nodes == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        if (count == 0) free(runtime->timer_nodes);
        runtime->timer_nodes = nodes;
        runtime->sensor_count = count;
    }
    for (uint32_t j = 0; j < count; ++j) runtime->timer_nodes[j] = UINT32_MAX;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        struct x3d_runtime_node *state = &runtime->nodes[i];
        state->occurrence = sulfur_scene_next_occurrence(asset,node->definition,UINT32_MAX);
        if (state->occurrence == UINT32_MAX && state->inline_state != NULL && state->inline_state->job != NULL) {
            struct x3d_runtime_inline *inline_state = state->inline_state;
            x3d_internal_cancel_inline_job(inline_state);
            inline_state->pending = inline_state->load && !inline_state->loaded && inline_state->url_count != 0;
        }
        const uint32_t group = node->kind == ROUTE_AUDIO_PROCESSOR ? x3d_internal_runtime_sound(runtime,node->definition) : UINT32_MAX;
        if (node->kind == ROUTE_TIMER || node->kind == ROUTE_AUDIO_CLIP ||
            (group != UINT32_MAX && !runtime->sounds[group].stream_destination &&
             x3d_internal_audio_processor_timed(runtime->sounds[group].processor.kind))) {
            state->sensor = UINT32_MAX;
            if (state->occurrence != UINT32_MAX) {
                status = sulfur_time_sensor_find(runtime->instance,state->occurrence,&state->sensor);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                runtime->timer_nodes[state->sensor] = i;
            }
        }
        if (state->interactive != NULL) {
            for (uint32_t o = state->occurrence; o != UINT32_MAX; o = sulfur_scene_next_occurrence(asset,node->definition,o)) {
                if (occurrences == X3D_SENSOR_OCCURRENCE_LIMIT) return SULFUR_STATUS_INVALID_RANGE;
                ++occurrences;
            }
        }
    }
    struct x3d_sensor_occurrence *samples = occurrences != 0 ? calloc(occurrences,sizeof(*samples)) : NULL;
    sulfur_scene_region_span *spans = runtime->has_environment && occurrences != 0 ? malloc(occurrences*sizeof(*spans)) : NULL;
    struct x3d_region_event *events = runtime->has_environment && occurrences != 0 ? malloc(3*occurrences*sizeof(*events)) : NULL;
    if ((occurrences != 0 && samples == NULL) ||
        (runtime->has_environment && occurrences != 0 && (spans == NULL || events == NULL))) {
        free(samples);
        free(spans);
        free(events);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t offset = 0;
    for (uint32_t i = 0; i < runtime->interactive_count; ++i) {
        const uint32_t index = runtime->interactive_nodes[i];
        struct x3d_runtime_node *state = &runtime->nodes[index];
        const struct x3d_route_node *node = &runtime->model->route_nodes[index];
        struct x3d_runtime_sensor *sensor = state->interactive;
        const uint32_t old_first = sensor->first, old_end = old_first+sensor->count;
        sensor->first = offset;
        bool selected = false;
        for (uint32_t o = state->occurrence; o != UINT32_MAX; o = sulfur_scene_next_occurrence(asset,node->definition,o)) {
            samples[offset].occurrence = o;
            for (uint32_t j = old_first; j < old_end; ++j) {
                if (runtime->sensor_occurrences[j].occurrence == o) {
                    samples[offset] = runtime->sensor_occurrences[j];
                    break;
                }
            }
            selected |= o == sensor->selected;
            ++offset;
        }
        sensor->count = offset-sensor->first;
        if (!selected && x3d_internal_is_pointing_sensor(sensor->config.kind)) {
            if (sensor->info.active && status == SULFUR_STATUS_SUCCESS) status = x3d_internal_end_pointing(runtime,index,time,false);
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_sensor_over(runtime,index,time,false);
        }
        if (sensor->count == 0 && runtime->keyboard == index) {
            runtime->keyboard = UINT32_MAX;
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_clear_keyboard_sensor(runtime,index,time);
        }
        if (!sulfur_scene_occurrence_exists(asset,sensor->info.occurrence)) sensor->info.occurrence = state->occurrence;
    }
    free(runtime->sensor_occurrences);
    free(runtime->region_spans);
    free(runtime->region_events);
    runtime->sensor_occurrences = samples;
    runtime->region_spans = spans;
    runtime->region_events = events;
    runtime->occurrence_count = occurrences;
    if (runtime->keyboard == UINT32_MAX) {
        for (uint32_t i = 0; i < runtime->interactive_count; ++i) {
            const uint32_t index = runtime->interactive_nodes[i];
            const struct x3d_runtime_sensor *sensor = runtime->nodes[index].interactive;
            if (sensor->count != 0 && sensor->config.enabled && x3d_internal_is_keyboard_sensor(sensor->config.kind)) {
                runtime->keyboard = index;
                break;
            }
        }
    }
    for (uint32_t i = 0; i < runtime->model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        if (node->definition == UINT32_MAX || sulfur_scene_get_definition(asset->native_scene,node->definition) != NULL) continue;
        for (uint32_t j = node->first_field; j != UINT32_MAX && status == SULFUR_STATUS_SUCCESS; j = runtime->model->route_fields[j].next) {
            struct x3d_runtime_field *field = &runtime->fields[j];
            if (field->input != 0) {
                status = sulfur_event_endpoint_remove(runtime->events,field->input);
                if (status == SULFUR_STATUS_SUCCESS) field->input = 0;
            }
            if (status == SULFUR_STATUS_SUCCESS && field->output != 0) {
                status = sulfur_event_endpoint_remove(runtime->events,field->output);
                if (status == SULFUR_STATUS_SUCCESS) field->output = 0;
            }
            if (status == SULFUR_STATUS_SUCCESS && field->prototype_input != 0) {
                status = sulfur_event_endpoint_remove(runtime->events,field->prototype_input);
                if (status == SULFUR_STATUS_SUCCESS) field->prototype_input = 0;
            }
            if (status == SULFUR_STATUS_SUCCESS && field->prototype_output != 0) {
                status = sulfur_event_endpoint_remove(runtime->events,field->prototype_output);
                if (status == SULFUR_STATUS_SUCCESS) field->prototype_output = 0;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) runtime->structure_revision = revision;
    return status;
}

static sulfur_status publish_lod_levels(sulfur_x3d_runtime *runtime, double time)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; status == SULFUR_STATUS_SUCCESS && i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        struct x3d_runtime_node *state = &runtime->nodes[i];
        uint32_t level = 0;
        if (node->kind != ROUTE_GROUP || node->node_type == NULL || strcmp(node->node_type, "LOD") != 0 ||
            node->definition == UINT32_MAX) continue;
        if (sulfur_scene_instance_lod_level(runtime->instance, node->definition, &level) != SULFUR_STATUS_SUCCESS) continue;
        if (state->lod_reported && state->lod_level == (int32_t)level) continue;
        state->lod_reported = true;
        state->lod_level = (int32_t)level;
        status = x3d_internal_emit_route_field(runtime, i, "level_changed", time,
            &(const struct x3d_event_value){.count = 1, .scalar = {(double)level}});
    }
    return status;
}

sulfur_status x3d_internal_advance_runtime_timers(sulfur_x3d_runtime *runtime,double time)
{
    runtime->error = SULFUR_STATUS_SUCCESS;
    sulfur_status status = refresh_runtime_topology(runtime,time);
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_announce_audio_fields(runtime,time);
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_advance_motion_frames(runtime,time);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_time_sensors_step(runtime->instance,time,x3d_internal_receive_time_output,runtime);
    if (status == SULFUR_STATUS_SUCCESS) status = runtime->error;
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_advance_load_sensors(runtime, time);
    if (status == SULFUR_STATUS_SUCCESS) status = publish_lod_levels(runtime, time);
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_dispatch_routes(runtime);
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_advance_motion_frames(runtime,time);
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_dispatch_routes(runtime);
    return status;
}

sulfur_status x3d_internal_refresh_runtime_tree(sulfur_x3d_runtime *runtime,double time)
{
    sulfur_status status = refresh_runtime_topology(runtime,time);
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = x3d_internal_refresh_runtime_tree(mounted,time);
    }
    return status;
}

static void service_requirements(const sulfur_x3d_runtime *runtime, sulfur_scene_document_runtime_state *state)
{
    if (runtime == NULL) return;
    state->has_audio |= runtime->model->audio_clip_count != 0 || runtime->model->sound_count != 0;
    state->has_scripts |= runtime->model->has_scripts;
    for (uint32_t i = 0; i < runtime->inline_count && !(state->has_scripts && state->has_audio); ++i) {
        service_requirements(runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted,state);
    }
}

bool x3d_internal_runtime_evaluated_at(const sulfur_x3d_runtime *runtime,double time)
{
    return runtime->initialized && runtime->time >= time && !runtime->script_preparing_step &&
        !sulfur_x3d_runtime_scripts_pending(runtime);
}

void x3d_internal_runtime_services(const sulfur_x3d_runtime *runtime,double sample_period,
    sulfur_scene_document_runtime_state *state)
{
    service_requirements(runtime,state);
    state->load_deadline = sulfur_x3d_runtime_inline_deadline(runtime);
    state->evaluation_deadline = fmin(sulfur_time_sensors_deadline(runtime->instance,sample_period),
        sulfur_x3d_runtime_motion_deadline(runtime));
    if (!runtime->initialized || sulfur_x3d_runtime_scripts_pending(runtime) ||
        sulfur_x3d_runtime_scripts_initializing(runtime)) {
        state->evaluation_deadline = runtime->time;
    }
}

sulfur_status sulfur_x3d_runtime_step(sulfur_x3d_runtime *runtime,double time,float aspect)
{
    if (runtime == NULL || runtime->stepping || !isfinite(time) || !(isfinite(aspect) && aspect > 0) ||
        (runtime->initialized && time < runtime->time) ||
        (runtime->script_preparing_step && time < runtime->script_step_time)) return SULFUR_STATUS_INVALID_ARGUMENT;
    runtime->stepping = true;
    runtime->aspect = aspect;
    if (runtime->script_config.worker_path != NULL) {
        if (!runtime->script_time_set) {
            runtime->script_start_time = time;
            runtime->script_time_set = true;
        }
        const double before_initialization = nextafter(runtime->script_start_time,-INFINITY);
        const double initialization_time = runtime->initialized ?
            (runtime->script_preparing_step ? runtime->script_step_time : time) :
            isfinite(before_initialization) ? before_initialization : runtime->script_start_time;
        const double cascade_time = x3d_internal_script_cascade_time(runtime);
        const uint64_t order = x3d_internal_script_callbacks_pending(runtime,0,true) ?
            UINT64_MAX : x3d_internal_script_input_order(runtime,cascade_time);
        x3d_internal_pump_scripts(runtime,initialization_time,cascade_time,order,false);
        if (runtime->shutting_down_scripts) {
            runtime->stepping = false;
            return SULFUR_STATUS_SUCCESS;
        }
        if (sulfur_x3d_runtime_scripts_initializing(runtime) || x3d_internal_script_callbacks_pending(runtime,0,true)) {
            runtime->stepping = false;
            return SULFUR_STATUS_SUCCESS;
        }
        sulfur_status status = x3d_internal_dispatch_routes(runtime);
        const double next_cascade = x3d_internal_script_cascade_time(runtime);
        if (status == SULFUR_STATUS_SUCCESS && isfinite(next_cascade) &&
            !x3d_internal_script_callbacks_pending(runtime,next_cascade,false))
            x3d_internal_pump_scripts(runtime,initialization_time,next_cascade,UINT64_MAX,true);
        if (status != SULFUR_STATUS_SUCCESS || sulfur_x3d_runtime_scripts_pending(runtime)) {
            if (status == SULFUR_STATUS_SUCCESS && runtime->initialized)
                status = sulfur_scene_instance_update_at(runtime->instance,runtime->time);
            runtime->stepping = false;
            return status;
        }
    }
    x3d_internal_initialize_inline_refresh(runtime,time);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0; i < 1024 && status == SULFUR_STATUS_SUCCESS; ++i) {
        const double boundary = runtime->initialized ? fmin(sulfur_time_sensors_deadline(runtime->instance,DBL_MAX/4),
            sulfur_x3d_runtime_motion_deadline(runtime)) : time;
        const double step = runtime->script_preparing_step ? runtime->script_step_time :
            boundary > runtime->time && boundary < time && runtime->initialized ? boundary : time;
        const double previous = runtime->initialized ? runtime->time : step;
        if (!runtime->script_preparing_step) status = x3d_internal_settle_regions(runtime,previous,step,status);
        if (status == SULFUR_STATUS_SUCCESS && runtime->script_config.worker_path != NULL &&
            (sulfur_x3d_runtime_scripts_pending(runtime) || x3d_internal_request_scripts_prepare(runtime,step))) {
            runtime->script_preparing_step = true;
            runtime->script_step_time = step;
            break;
        }
        runtime->script_preparing_step = false;
        if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_advance_runtime_timers(runtime,step);
        runtime->initialized = true;
        runtime->time = step;
        if (status == SULFUR_STATUS_SUCCESS && (runtime->has_environment || runtime->inline_count != 0 ||
            runtime->structure_revision != sulfur_scene_instance_structure_revision(runtime->instance)))
            status = x3d_internal_settle_regions(runtime,step,step,status);
        if (step == time || sulfur_x3d_runtime_scripts_pending(runtime)) break;
        if (i == 1023) status = SULFUR_STATUS_INVALID_RANGE;
    }
    if (status == SULFUR_STATUS_SUCCESS && runtime->initialized)
        status = sulfur_scene_instance_update_at(runtime->instance,runtime->time);
    if (status == SULFUR_STATUS_SUCCESS && runtime->initialized && runtime->audio != NULL) {
        status = x3d_internal_update_audio(runtime);
        if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_dispatch_routes(runtime);
    }
    runtime->stepping = false;
    return status;
}

enum { X3D_RUNTIME_STATE_VERSION = 1 };

struct x3d_node_snapshot {
    sulfur_spatial_transform transform;
    sulfur_texture_transform texture;
    sulfur_scene_navigation navigation;
    sulfur_fog fog;
    sulfur_mesh_material material;
    sulfur_scene_light light;
    sulfur_quatd rotation_baseline;
    float acoustic_coefficients[4];
    int32_t integer_key, motion_loa;
    uint64_t sequence_index;
    bool acoustic_enabled, acoustic_edited, material_initialized, light_initialized, visible, toggle;
    bool sequence_emitted, has_motion_loa;
};

static uint64_t x3d_state_signature(const sulfur_x3d_runtime *runtime)
{
    const uint32_t values[] = {runtime->model->node_count, runtime->model->motion_count, runtime->model->field_count,
        runtime->interactive_count, runtime->inline_count, (uint32_t)sizeof(struct x3d_node_snapshot),
        (uint32_t)sizeof(struct x3d_motion_state)};
    uint64_t hash = UINT64_C(14695981039346656037);
    const unsigned char *bytes = (const unsigned char *)values;
    for (size_t i = 0; i < sizeof(values); ++i) hash = (hash^bytes[i])*UINT64_C(1099511628211);
    return hash;
}

static void x3d_state_append(unsigned char **data,size_t *size,size_t *capacity,const void *bytes,size_t count,bool *failed)
{
    if (*failed || count == 0) return;
    if (*size+count > *capacity) {
        size_t grown = *capacity < 256 ? 256 : *capacity;
        while (grown < *size+count) grown *= 2;
        unsigned char *next = realloc(*data,grown);
        if (next == NULL) {
            *failed = true;
            return;
        }
        *data = next;
        *capacity = grown;
    }
    memcpy(*data+*size,bytes,count);
    *size += count;
}

/* Saved Script state is encoded and decoded under the same value budget as the Scripts' worker policy. */
static void script_state_limits(const sulfur_x3d_runtime *runtime,sulfur_embed_value_limits *limits)
{
    sulfur_execution_policy defaults;
    sulfur_execution_policy_default(SULFUR_EXECUTION_X3D,&defaults);
    const sulfur_execution_policy *policy = runtime->root->script_config.policy;
    sulfur_execution_policy_value_limits(policy != NULL ? policy : &defaults,limits);
}

sulfur_status x3d_internal_runtime_capture_state(const sulfur_x3d_runtime *runtime,sulfur_scene_state *state)
{
    if (runtime == NULL || state == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_embed_value_limits script_limits;
    script_state_limits(runtime,&script_limits);
    unsigned char *data = NULL;
    size_t size = 0, capacity = 0;
    bool failed = false;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const uint64_t signature = x3d_state_signature(runtime);
    const uint8_t initialized = runtime->initialized;
    x3d_state_append(&data,&size,&capacity,&signature,sizeof(signature),&failed);
    x3d_state_append(&data,&size,&capacity,&runtime->time,sizeof(runtime->time),&failed);
    x3d_state_append(&data,&size,&capacity,&initialized,sizeof(initialized),&failed);
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_runtime_node *node = &runtime->nodes[i];
        struct x3d_node_snapshot value;
        memset(&value,0,sizeof(value));
        value.transform = node->transform;
        value.texture = node->texture;
        value.navigation = node->navigation;
        value.fog = node->fog;
        value.material = node->material;
        value.light = node->light;
        value.rotation_baseline = node->rotation_baseline;
        memcpy(value.acoustic_coefficients,node->acoustic_coefficients,sizeof(value.acoustic_coefficients));
        value.integer_key = node->integer_key;
        value.motion_loa = node->motion_loa;
        value.sequence_index = node->sequence_index;
        value.acoustic_enabled = node->acoustic_enabled;
        value.acoustic_edited = node->acoustic_edited;
        value.material_initialized = node->material_initialized;
        value.light_initialized = node->light_initialized;
        value.visible = node->visible;
        value.toggle = node->toggle;
        value.sequence_emitted = node->sequence_emitted;
        value.has_motion_loa = node->has_motion_loa;
        x3d_state_append(&data,&size,&capacity,&value,sizeof(value),&failed);
        const sulfur_embed_value *script = NULL;
        size_t encoded = 0;
        unsigned char *bytes = NULL;
        if (node->script_state_pending) script = &node->script_state;
        else if (node->script != NULL && x3d_script_get_state(node->script,&script) != SULFUR_STATUS_SUCCESS) script = NULL;
        if (script != NULL && sulfur_embed_value_encode_with_limits(script,&script_limits,NULL,0,&encoded) == SULFUR_STATUS_SUCCESS &&
            (bytes = malloc(encoded != 0 ? encoded : 1)) != NULL &&
            sulfur_embed_value_encode_with_limits(script,&script_limits,bytes,encoded,&encoded) == SULFUR_STATUS_SUCCESS) {
        } else {
            if (script != NULL && status == SULFUR_STATUS_SUCCESS)
                status = sulfur_scene_state_add_unsupported(state,"X3D: script field values that cannot be encoded");
            encoded = 0;
        }
        if (script != NULL && script->kind == SULFUR_EMBED_ARRAY && script->as.array.count == 4 &&
            script->as.array.items[3].kind == SULFUR_EMBED_ARRAY) {
            const sulfur_embed_value *skipped = &script->as.array.items[3];
            for (size_t j = 0; j < skipped->as.array.count && status == SULFUR_STATUS_SUCCESS; ++j) {
                const sulfur_embed_value *name = &skipped->as.array.items[j];
                char text[192];
                if (name->kind != SULFUR_EMBED_STRING) continue;
                snprintf(text,sizeof(text),"X3D: script variable %.*s holds a value that is not plain data",
                    (int)(name->as.string.size < 120 ? name->as.string.size : 120),name->as.string.data);
                status = sulfur_scene_state_add_unsupported(state,text);
            }
        }
        const uint64_t length = encoded;
        x3d_state_append(&data,&size,&capacity,&length,sizeof(length),&failed);
        x3d_state_append(&data,&size,&capacity,bytes,encoded,&failed);
        free(bytes);
        if (status == SULFUR_STATUS_SUCCESS && (node->text_edited || node->sequence_edited[0] || node->sequence_edited[1]))
            status = sulfur_scene_state_add_unsupported(state,"X3D: edited text and sequencer keys");
        if (status == SULFUR_STATUS_SUCCESS && (node->edited_points.count != 0 || node->edited_indices.count != 0 ||
            node->displacements != NULL))
            status = sulfur_scene_state_add_unsupported(state,"X3D: edited geometry coordinates and displacers");
        if (status == SULFUR_STATUS_SUCCESS && node->edited_motion != NULL)
            status = sulfur_scene_state_add_unsupported(state,"X3D: edited HAnim motions");
    }
    x3d_state_append(&data,&size,&capacity,runtime->motions,runtime->model->motion_count*sizeof(*runtime->motions),&failed);
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted != NULL)
            status = sulfur_scene_state_add_unsupported(state,"X3D: loaded Inline scene runtime state");
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = failed ? SULFUR_STATUS_ALLOCATION_FAILED : sulfur_scene_state_set_section(state,
            SULFUR_SCENE_STATE_TAG('X','3','D','R'),X3D_RUNTIME_STATE_VERSION,data,size);
    free(data);
    return status;
}

sulfur_status x3d_internal_runtime_restore_state(sulfur_x3d_runtime *runtime,const sulfur_scene_state *state)
{
    const void *section;
    size_t size;
    uint32_t version;
    if (runtime == NULL || state == NULL || runtime->stepping) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_embed_value_limits script_limits;
    script_state_limits(runtime,&script_limits);
    if (sulfur_scene_state_get_section(state,SULFUR_SCENE_STATE_TAG('X','3','D','R'),&version,&section,&size) !=
        SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (version != X3D_RUNTIME_STATE_VERSION) return SULFUR_STATUS_UNSUPPORTED;
    const unsigned char *bytes = section;
    const size_t header = sizeof(uint64_t)+sizeof(double)+1;
    uint64_t signature;
    if (size < header) return SULFUR_STATUS_INVALID_ARGUMENT;
    memcpy(&signature,bytes,sizeof(signature));
    if (signature != x3d_state_signature(runtime)) return SULFUR_STATUS_INVALID_ARGUMENT;
    size_t offset = header;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        uint64_t length;
        if (size-offset < sizeof(struct x3d_node_snapshot)+sizeof(length)) return SULFUR_STATUS_INVALID_ARGUMENT;
        offset += sizeof(struct x3d_node_snapshot);
        memcpy(&length,bytes+offset,sizeof(length));
        offset += sizeof(length);
        if (length > size-offset) return SULFUR_STATUS_INVALID_ARGUMENT;
        sulfur_embed_value script = {0};
        if (length != 0) {
            if (sulfur_embed_value_decode_with_limits(bytes+offset,length,&script_limits,&script) != SULFUR_STATUS_SUCCESS ||
                script.kind != SULFUR_EMBED_ARRAY) {
                sulfur_embed_value_release(&script);
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            sulfur_embed_value_release(&script);
        }
        offset += length;
    }
    if (size-offset != runtime->model->motion_count*sizeof(*runtime->motions)) return SULFUR_STATUS_INVALID_ARGUMENT;
    memcpy(&runtime->time,bytes+sizeof(uint64_t),sizeof(runtime->time));
    runtime->initialized = bytes[sizeof(uint64_t)+sizeof(double)] != 0;
    offset = header;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        struct x3d_runtime_node *node = &runtime->nodes[i];
        struct x3d_node_snapshot value;
        uint64_t length;
        memcpy(&value,bytes+offset,sizeof(value));
        offset += sizeof(value);
        memcpy(&length,bytes+offset,sizeof(length));
        offset += sizeof(length);
        node->transform = value.transform;
        node->texture = value.texture;
        node->navigation = value.navigation;
        node->fog = value.fog;
        sulfur_mesh_material_copy_references(&value.material,&node->material);
        node->material = value.material;
        value.light.name = node->light.name;
        node->light = value.light;
        node->rotation_baseline = value.rotation_baseline;
        memcpy(node->acoustic_coefficients,value.acoustic_coefficients,sizeof(value.acoustic_coefficients));
        node->integer_key = value.integer_key;
        node->motion_loa = value.motion_loa;
        node->sequence_index = (size_t)value.sequence_index;
        node->acoustic_enabled = value.acoustic_enabled;
        node->acoustic_edited = value.acoustic_edited;
        node->material_initialized = value.material_initialized;
        node->light_initialized = value.light_initialized;
        node->visible = value.visible;
        node->toggle = value.toggle;
        node->sequence_emitted = value.sequence_emitted;
        node->has_motion_loa = value.has_motion_loa;
        if (length != 0 && status == SULFUR_STATUS_SUCCESS) {
            sulfur_embed_value decoded = {0};
            status = sulfur_embed_value_decode_with_limits(bytes+offset,length,&script_limits,&decoded);
            if (status == SULFUR_STATUS_SUCCESS && node->script != NULL) {
                status = x3d_script_set_state(node->script,&decoded);
                sulfur_embed_value_release(&decoded);
            } else if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_embed_value_release(&node->script_state);
                node->script_state = decoded;
                node->script_state_pending = true;
            }
        }
        offset += length;
    }
    memcpy(runtime->motions,bytes+offset,runtime->model->motion_count*sizeof(*runtime->motions));
    return status;
}
