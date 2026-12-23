#define _GNU_SOURCE
#include "x3d_internal.h"

struct x3d_voice_candidate {
    uint32_t definition, index, occurrence;
    float priority, intensity;
    double start;
    bool processed, active, stream;
};

static sulfur_status compile_audio_node(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice,uint32_t occurrence,
    struct x3d_graph_node **result);

static sulfur_scene_audio_emitter sound_emitter(const sulfur_x3d_runtime *runtime,
    const struct x3d_runtime_voice *voice)
{
    sulfur_scene_audio_emitter emitter = sulfur_scene_audio_emitter_default();
    if (voice->source == UINT32_MAX) {
        emitter.spatialize = false;
        emitter.profile.distance_model = SULFUR_AUDIO_DISTANCE_NONE;
    } else {
        const struct x3d_sound *source = &runtime->sounds[voice->source];
        emitter = source->emitter;
        emitter.gain *= source->enabled ? source->intensity : 0.f;
    }
    const float clip_gain = voice->clip == UINT32_MAX ? 1.f : runtime->clips[voice->clip].gain;
    double gain = (double)emitter.gain * clip_gain;
    if (voice->destination != UINT32_MAX) {
        const struct x3d_sound *destination = &runtime->sounds[voice->destination];
        gain *= destination->enabled ? destination->emitter.gain : 0.f;
    }
    emitter.gain = (float)fmin(gain,FLT_MAX);
    return emitter;
}

static const char *destination_mismatch(const struct x3d_runtime_audio *audio,const struct x3d_sound *destination,
    const sulfur_audio_layout *layout)
{
    const char *device = audio->config.destination_device_id;
    if (*destination->device != 0 && (device == NULL || strcmp(device,destination->device) != 0))
        return "mediaDeviceID";
    if ((destination->channel_mode == SULFUR_AUDIO_CHANNELS_EXPLICIT && layout->speaker_count != destination->max_channels) ||
        (destination->channel_mode == SULFUR_AUDIO_CHANNELS_CLAMPED_MAX && layout->speaker_count > destination->max_channels))
        return "maxChannelCount";
    return NULL;
}

static sulfur_status emit_destination_state(sulfur_x3d_runtime *runtime,uint32_t node,const struct x3d_sound *destination,
    double time,bool channels)
{
    const struct x3d_runtime_audio *audio = runtime->root->audio;
    sulfur_audio_layout layout;
    sulfur_status status = sulfur_audio_renderer_get_layout(audio->config.renderer,&layout);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const bool available = destination_mismatch(audio,destination,&layout) == NULL;
    if (channels) status = x3d_internal_emit_route_field(runtime,node,"channelCount",time,
        &(const struct x3d_event_value){.count = 1,.scalar = {available ? layout.speaker_count : 0}});
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_emit_route_field(runtime,node,"isActive",time,
        &(const struct x3d_event_value){.count = 1,.scalar = {available && destination->enabled}});
    return status;
}

uint32_t x3d_internal_runtime_sound(const sulfur_x3d_runtime *runtime,uint32_t definition)
{
    for (uint32_t i = 0; i < runtime->model->sound_count; ++i) {
        if (runtime->sounds[i].definition+runtime->mapping.definition == definition) return i;
    }
    return UINT32_MAX;
}

uint32_t x3d_internal_runtime_clip(const sulfur_x3d_runtime *runtime,uint32_t definition)
{
    for (uint32_t i = 0; i < runtime->model->audio_clip_count; ++i) {
        if (runtime->model->audio_clips[i].definition+runtime->mapping.definition == definition) return i;
    }
    return UINT32_MAX;
}

static uint64_t audio_frame(const struct x3d_runtime_audio *audio,double time)
{
    const double frames = (time-audio->config.time_origin)*audio->config.sample_rate;
    return frames > 0 ? (uint64_t)frames : 0;
}

static const struct x3d_audio_clip *runtime_audio_clip(const sulfur_x3d_runtime *runtime,uint32_t clip)
{
    return runtime->clips[clip].replaced ? &runtime->clips[clip].replacement : &runtime->model->audio_clips[clip];
}

static sulfur_status refresh_audio_input(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice,double timestamp)
{
    const struct x3d_audio_clip *definition = &runtime->model->audio_clips[voice->clip];
    const struct x3d_runtime_clip *playback = &runtime->clips[voice->clip];
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (voice->oscillator != NULL) {
        status = sulfur_audio_node_set_param(voice->oscillator,SULFUR_AUDIO_PARAM_FREQUENCY,playback->frequency);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_param(voice->oscillator,SULFUR_AUDIO_PARAM_DETUNE,playback->detune);
    } else if (definition->kind <= AUDIO_BUFFER) {
        const float pitch = definition->kind == AUDIO_BUFFER ?
            playback->pitch * exp2f(playback->detune / 1200.f) : playback->pitch;
        if (definition->kind == AUDIO_BUFFER)
            status = sulfur_audio_sound_set_playback_rate(voice->sound,pitch);
        else status = sulfur_audio_sound_ramp(voice->sound,SULFUR_AUDIO_SOUND_PITCH,pitch,
            audio_frame(runtime->root->audio,timestamp),0);
        if (status == SULFUR_STATUS_RESOURCE_BUSY) status = sulfur_audio_sound_set_pitch(voice->sound,pitch);
        if (status == SULFUR_STATUS_SUCCESS && voice->decoder == NULL)
            status = sulfur_audio_sound_set_looping(voice->sound,playback->loop);
    }
    return status;
}

static sulfur_status refresh_sound_voices(sulfur_x3d_runtime *runtime,uint32_t sound,uint32_t clip,double timestamp)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->voice_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct x3d_runtime_voice *voice = &runtime->voices[i];
        if (sound != UINT32_MAX && voice->source != sound && voice->destination != sound) continue;
        if (voice->element != NULL && (clip == UINT32_MAX || voice->clip == clip)) {
            const sulfur_scene_audio_emitter emitter = sound_emitter(runtime,voice);
            status = sulfur_scene_audio_set_emitter(runtime->root->audio->bridge,voice->element,&emitter);
            if (status == SULFUR_STATUS_SUCCESS && clip != UINT32_MAX)
                status = refresh_audio_input(runtime,voice,timestamp);
        }
        if (clip == UINT32_MAX || voice->processing == NULL) continue;
        for (uint32_t j = 0; j < voice->processing->count && status == SULFUR_STATUS_SUCCESS; ++j) {
            struct x3d_runtime_voice *input = voice->processing->nodes[j].source;
            if (input == NULL || input->sound == NULL || input->clip != clip) continue;
            status = refresh_audio_input(runtime,input,timestamp);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_audio_sound_set_gain(input->sound,runtime->clips[clip].gain);
        }
    }
    return status;
}

sulfur_status x3d_internal_update_audio_clip(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,const double *values,
    double timestamp,bool *accepted)
{
    const uint32_t clip = x3d_internal_runtime_clip(runtime,runtime->model->route_nodes[node].definition);
    if (clip == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_runtime_clip *playback = &runtime->clips[clip];
    const struct x3d_audio_clip *definition = runtime_audio_clip(runtime,clip);
    const double value = values[0];
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    *accepted = isfinite(value);
    if (!*accepted) return status;
    if (x3d_internal_token_in("pitch speed playbackRate detune",name) && definition->kind <= AUDIO_BUFFER) {
        const float rate = strcmp(name,"detune") == 0 ? playback->pitch : (float)value;
        const float detune = strcmp(name,"detune") == 0 ? (float)value : playback->detune;
        const double pitch = rate * exp2((definition->kind == AUDIO_BUFFER ? detune : 0.f) / 1200.0);
        *accepted = fabs(pitch) <= SULFUR_AUDIO_MAX_PITCH && (definition->kind == AUDIO_BUFFER || pitch > 0);
        if (!*accepted) return status;
        playback->pitch = rate;
        playback->detune = detune;
        if (definition->duration > 0) {
            bool interval_accepted;
            if (pitch != 0)
                status = x3d_internal_apply_time_input(runtime,node,"cycleInterval",definition->duration/fabs(pitch),&interval_accepted);
            if (status == SULFUR_STATUS_SUCCESS && definition->kind == AUDIO_BUFFER)
                status = x3d_internal_apply_time_input(runtime,node,"loop",playback->loop || pitch == 0,&interval_accepted);
        }
    } else if (strcmp(name,"gain") == 0) {
        *accepted = value >= 0 && value <= FLT_MAX;
        if (*accepted) playback->gain = (float)value;
    } else if (strcmp(name,"frequency") == 0 || strcmp(name,"detune") == 0) {
        const bool frequency = strcmp(name,"frequency") == 0;
        *accepted = fabs(value) <= FLT_MAX && (!frequency || value >= 0);
        if (*accepted) {
            if (frequency) playback->frequency = (float)value;
            else playback->detune = (float)value;
        }
    } else if (strcmp(name,"position") == 0) {
        *accepted = isfinite(values[1]) && isfinite(values[2]);
        if (*accepted) playback->position = (sulfur_vec3d){values[0],values[1],values[2]};
    } else if (strcmp(name,"orientation") == 0) {
        sulfur_quatd orientation = sulfur_quatd_identity();
        *accepted = values[3] == 0 || sulfur_quatd_from_axis_angle((sulfur_vec3d){values[0],values[1],values[2]},
            values[3],&orientation) == SULFUR_STATUS_SUCCESS;
        if (*accepted) playback->orientation = orientation;
    } else if (strcmp(name,"trackCurrentView") == 0) {
        playback->track_view = value != 0;
    } else if (strcmp(name,"dopplerEnabled") == 0) {
        playback->doppler = value != 0;
    } else {
        const bool loop = strcmp(name,"loop") == 0;
        status = x3d_internal_apply_time_input(runtime,node,name,loop && definition->kind == AUDIO_BUFFER && playback->pitch == 0.f ?
            1 : value,accepted);
        if (status == SULFUR_STATUS_SUCCESS && loop) playback->loop = value != 0;
    }
    if (*accepted && status == SULFUR_STATUS_SUCCESS && runtime->root->audio != NULL)
        status = refresh_sound_voices(runtime,UINT32_MAX,clip,timestamp);
    return status;
}

sulfur_status x3d_internal_update_acoustic_properties(sulfur_x3d_runtime *runtime,uint32_t node,const char *field,
    double value,bool *accepted)
{
    struct x3d_runtime_node *state = &runtime->nodes[node];
    const struct x3d_route_node *route = &runtime->model->route_nodes[node];
    float coefficients[4];
    bool enabled = state->acoustic_edited ? state->acoustic_enabled : route->binding->acoustic_enabled;
    memcpy(coefficients,state->acoustic_edited ? state->acoustic_coefficients : route->binding->acoustic_coefficients,
        sizeof(coefficients));
    if (strcmp(field,"enabled") == 0) enabled = value != 0;
    else {
        const char *const names[] = {"absorption","diffuse","refraction","specular"};
        for (size_t i = 0; i < sizeof(names)/sizeof(*names); ++i) {
            if (strcmp(names[i],field) == 0) coefficients[i] = (float)value;
        }
    }
    sulfur_audio_acoustic_material material;
    *accepted = sulfur_audio_acoustic_material_from_coefficients(coefficients[0],coefficients[1],
        coefficients[2],coefficients[3],&material) == SULFUR_STATUS_SUCCESS;
    if (*accepted) {
        memcpy(state->acoustic_coefficients,coefficients,sizeof(coefficients));
        state->acoustic_enabled = enabled;
        state->acoustic_edited = true;
        if (runtime->root->audio != NULL) runtime->root->audio->acoustics_prepared = false;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_update_audio_processor(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,
    const struct x3d_event_value *payload,double timestamp,bool *accepted)
{
    const uint32_t group = x3d_internal_runtime_sound(runtime,runtime->model->route_nodes[node].definition);
    if (group == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_sound *sound = &runtime->sounds[group];
    struct x3d_audio_processor next = sound->processor;
    const double value = payload->scalar[0];
    const char *text = payload->text != NULL ? payload->text : "";
    sulfur_audio_param parameter = 0;
    bool enabled = sound->enabled;
    *accepted = true;
    if (strcmp(name,"enabled") == 0) {
        enabled = value != 0;
        if (x3d_internal_audio_processor_timed(next.kind) && runtime->nodes[node].sensor != UINT32_MAX) {
            const sulfur_status status = x3d_internal_apply_time_input(runtime,node,name,value,accepted);
            if (status != SULFUR_STATUS_SUCCESS || !*accepted) return status;
        }
    } else if (x3d_internal_token_in("startTime stopTime pauseTime resumeTime",name)) {
        if (runtime->nodes[node].sensor == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
        return x3d_internal_apply_time_input(runtime,node,name,value,accepted);
    } else if (strcmp(name,"channelSelection") == 0) {
        *accepted = value >= 0 && value < SULFUR_AUDIO_MAX_CHANNELS;
        if (*accepted) next.selected_channel = (uint32_t)value;
    } else if (strcmp(name,"channelCountMode") == 0) {
        next.channels.mode = x3d_internal_audio_channel_count_mode(text);
        *accepted = next.channels.mode != 0;
    } else if (strcmp(name,"channelInterpretation") == 0) {
        next.channels.interpretation = x3d_internal_audio_channel_interpretation(text);
        *accepted = next.channels.interpretation != 0;
    } else if (strcmp(name,"oversample") == 0) {
        *accepted = x3d_internal_token_in("NONE 2X 4X",text);
        next.oversample = strcmp(text,"2X") == 0 ? 2 : strcmp(text,"4X") == 0 ? 4 : 1;
    } else if (strcmp(name,"type") == 0) {
        next.filter = x3d_internal_audio_filter_type(text);
        *accepted = next.filter != 0;
    } else if (x3d_internal_token_in("fftSize minDecibels maxDecibels smoothingTimeConstant",name)) {
        if (strcmp(name,"fftSize") == 0) next.analyser.fft_size = value >= 0 && value <= UINT32_MAX ? (uint32_t)value : 0;
        else if (strcmp(name,"minDecibels") == 0) next.analyser.min_decibels = (float)value;
        else if (strcmp(name,"maxDecibels") == 0) next.analyser.max_decibels = (float)value;
        else next.analyser.smoothing = (float)value;
        *accepted = sulfur_audio_analyser_configuration_valid(&next.analyser);
    } else if (strcmp(name,"delayTime") == 0) {
        *accepted = value >= 0 && value <= next.max_delay;
        next.delay = value;
        parameter = SULFUR_AUDIO_PARAM_DELAY_TIME;
    } else {
        *accepted = isfinite(value) && fabs(value) <= FLT_MAX;
        if (!*accepted) return SULFUR_STATUS_SUCCESS;
        const float number = (float)value;
        if (strcmp(name,"gain") == 0) {
            next.gain = number;
            if (next.kind == SULFUR_AUDIO_NODE_BIQUAD) parameter = SULFUR_AUDIO_PARAM_GAIN;
        } else if (strcmp(name,"frequency") == 0 && number >= 0) {
            next.frequency = number;
            parameter = SULFUR_AUDIO_PARAM_FREQUENCY;
        } else if (strcmp(name,"qualityFactor") == 0 && number >= 0) {
            next.quality = number;
            parameter = SULFUR_AUDIO_PARAM_Q;
        } else if (strcmp(name,"detune") == 0) {
            next.detune = number;
            parameter = SULFUR_AUDIO_PARAM_DETUNE;
        } else {
            for (size_t i = 0; i < sizeof(x3d_internal_compressor_parameters)/sizeof(*x3d_internal_compressor_parameters); ++i) {
                if (strcmp(name,x3d_internal_compressor_fields[i]) == 0) {
                    next.dynamics[i] = number;
                    parameter = x3d_internal_compressor_parameters[i];
                    break;
                }
            }
            *accepted = parameter != 0;
        }
    }
    if (!*accepted) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->voice_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct x3d_runtime_graph *graph = runtime->voices[i].processing;
        if (graph == NULL) continue;
        for (uint32_t j = 0; j < graph->count && status == SULFUR_STATUS_SUCCESS; ++j) {
            struct x3d_graph_node *entry = &graph->nodes[j];
            if (entry->group != group) continue;
            if (parameter != 0) {
                const uint64_t frame = audio_frame(runtime->root->audio,timestamp);
                status = sulfur_audio_node_set_param_at(entry->node,parameter,(float)value,frame);
            } else if (x3d_internal_token_in("fftSize minDecibels maxDecibels smoothingTimeConstant",name)) {
                status = sulfur_audio_node_set_analyser(entry->node,&next.analyser);
            } else if (strcmp(name,"oversample") == 0) {
                if (next.oversample != sound->processor.oversample)
                    status = sulfur_audio_node_set_waveshaper_oversample(entry->node,next.oversample);
            } else if (strcmp(name,"type") == 0) {
                status = sulfur_audio_node_set_biquad(entry->node,next.filter);
            } else if (strcmp(name,"channelSelection") == 0 && next.selected_channel < graph->channel_capacity) {
                status = sulfur_audio_node_select_channel(entry->node,next.selected_channel);
            } else if (x3d_internal_token_in("channelCountMode channelInterpretation",name)) {
                sulfur_audio_channel_configuration config = next.channels;
                if (next.kind == SULFUR_AUDIO_NODE_CHANNEL_MERGER) {
                    config.channel_count = 1;
                    config.mode = SULFUR_AUDIO_CHANNELS_EXPLICIT;
                }
                if ((next.kind == SULFUR_AUDIO_NODE_CONVOLVER || next.kind == SULFUR_AUDIO_NODE_COMPRESSOR) &&
                    config.mode == SULFUR_AUDIO_CHANNELS_MAX) config.mode = SULFUR_AUDIO_CHANNELS_CLAMPED_MAX;
                status = sulfur_audio_node_set_channel_configuration(entry->input,&config);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sound->processor = next;
        sound->enabled = enabled;
    }
    return status;
}

sulfur_status x3d_internal_update_sound(sulfur_x3d_runtime *runtime,uint32_t node,const char *name,const double *values,
    double timestamp,bool *accepted)
{
    const uint32_t index = x3d_internal_runtime_sound(runtime,runtime->model->route_nodes[node].definition);
    if (index == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_sound *sound = &runtime->sounds[index];
    sulfur_scene_audio_emitter emitter = sound->emitter;
    const sulfur_vec3d vector = {values[0],values[1],values[2]};
    if (strcmp(name,"location") == 0) emitter.location = vector;
    else if (strcmp(name,"direction") == 0) emitter.direction = vector;
    else if (strcmp(name,"gain") == 0) emitter.gain = (float)values[0];
    else if (strcmp(name,"referenceDistance") == 0) emitter.min_front = emitter.min_back = values[0];
    else if (strcmp(name,"maxDistance") == 0) emitter.max_front = emitter.max_back = values[0];
    else if (strcmp(name,"coneInnerAngle") == 0) emitter.profile.cone_inner_angle = values[0];
    else if (strcmp(name,"coneOuterAngle") == 0) emitter.profile.cone_outer_angle = values[0];
    else if (strcmp(name,"coneOuterGain") == 0) emitter.profile.cone_outer_gain = (float)values[0];
    else if (strcmp(name,"rolloffFactor") == 0) emitter.profile.rolloff = values[0];
    else if (strcmp(name,"minFront") == 0) emitter.min_front = values[0];
    else if (strcmp(name,"minBack") == 0) emitter.min_back = values[0];
    else if (strcmp(name,"maxFront") == 0) emitter.max_front = values[0];
    else if (strcmp(name,"maxBack") == 0) emitter.max_back = values[0];
    const bool enabled = strcmp(name,"enabled") == 0 ? values[0] != 0 : sound->enabled;
    const float intensity = strcmp(name,"intensity") == 0 ? (float)values[0] : sound->intensity;
    const float priority = strcmp(name,"priority") == 0 ? (float)values[0] : sound->priority;
    *accepted = priority >= 0 && priority <= 1 && isfinite(emitter.location.x) && isfinite(emitter.location.y) && isfinite(emitter.location.z) &&
        isfinite(emitter.direction.x) && isfinite(emitter.direction.y) && isfinite(emitter.direction.z) &&
        sulfur_vec3d_length_sq(emitter.direction) > 0 && isfinite(emitter.gain) && emitter.gain >= 0 &&
        intensity >= 0 && intensity <= 1 && sulfur_audio_spatial_profile_valid(&emitter.profile) &&
        emitter.min_front >= 0 && emitter.min_back >= 0 && emitter.max_front >= emitter.min_front &&
        emitter.max_back >= emitter.min_back && isfinite(emitter.max_front) && isfinite(emitter.max_back);
    if (!*accepted) return SULFUR_STATUS_SUCCESS;
    const bool enabled_changed = sound->enabled != enabled;
    sound->emitter = emitter;
    sound->enabled = enabled;
    sound->intensity = intensity;
    sound->priority = priority;
    if (strcmp(name,"dopplerEnabled") == 0) sound->doppler = values[0] != 0;
    if (strcmp(name,"spatialize") == 0) sound->emitter.spatialize = values[0] != 0;
    if (runtime->root->audio == NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = refresh_sound_voices(runtime,index,UINT32_MAX,timestamp);
    if (status == SULFUR_STATUS_SUCCESS && sound->destination && enabled_changed)
        status = emit_destination_state(runtime,node,sound,timestamp,false);
    return status;
}

sulfur_status x3d_internal_announce_audio_fields(sulfur_x3d_runtime *runtime,double time)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const bool destinations = !runtime->destinations_announced && runtime->root->audio != NULL;
    for (uint32_t i = 0; (!runtime->durations_announced || destinations) &&
        i < runtime->model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        if (destinations && node->kind == ROUTE_SOUND) {
            const uint32_t group = x3d_internal_runtime_sound(runtime,node->definition);
            if (group != UINT32_MAX && runtime->sounds[group].destination)
                status = emit_destination_state(runtime,i,&runtime->sounds[group],time,true);
        }
        if (runtime->durations_announced || node->kind != ROUTE_AUDIO_CLIP) continue;
        const uint32_t clip = x3d_internal_runtime_clip(runtime,node->definition);
        if (clip == UINT32_MAX) continue;
        const struct x3d_audio_clip *source = runtime_audio_clip(runtime,clip);
        if (source->kind == AUDIO_CLIP)
            status = x3d_internal_emit_route_field(runtime,i,"duration_changed",time,
                &(const struct x3d_event_value){.count = 1,.scalar = {source->duration}});
        if (source->kind == AUDIO_BUFFER) {
            sulfur_audio_buffer_view view = {0};
            if (source->resource != NULL) status = sulfur_audio_resource_get_view(source->resource,&view);
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_emit_route_field(runtime,i,"bufferDuration",time,
                &(const struct x3d_event_value){.count = 1,.scalar = {fmax(0,source->duration)}});
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_emit_route_field(runtime,i,"bufferLength",time,
                &(const struct x3d_event_value){.count = 1,.scalar = {view.frames}});
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_emit_route_field(runtime,i,"channelCount",time,
                &(const struct x3d_event_value){.count = 1,.scalar = {view.format.channel_count}});
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    runtime->durations_announced = true;
    runtime->destinations_announced |= destinations;
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = x3d_internal_announce_audio_fields(mounted,time);
    }
    return status;
}

sulfur_status x3d_internal_update_audio_stream(sulfur_x3d_runtime *runtime,uint32_t node,const struct x3d_event_value *value)
{
    uint32_t definition = runtime->model->route_nodes[node].definition;
    const uint32_t clip = x3d_internal_runtime_clip(runtime,definition);
    const uint32_t group = x3d_internal_runtime_sound(runtime,definition);
    if (value->count > X3D_URL_COUNT || value->bytes > X3D_URL_BYTES) return SULFUR_STATUS_INVALID_RANGE;
    struct x3d_stream_identifiers *current;
    const struct x3d_stream_identifiers *authored;
    if (group != UINT32_MAX && runtime->sounds[group].stream_destination) {
        current = &runtime->sounds[group].identifiers;
        authored = &runtime->model->sounds[group].identifiers;
    } else if (clip != UINT32_MAX && runtime->model->audio_clips[clip].kind == AUDIO_STREAM) {
        current = &runtime->clips[clip].identifiers;
        authored = &runtime->model->audio_clips[clip].identifiers;
    } else return SULFUR_STATUS_UNSUPPORTED;
    struct x3d_stream_identifiers next = {0};
    if (value->count != 0) {
        next.values = calloc(value->count,sizeof(*next.values));
        if (next.values == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const char *string = value->strings;
    for (; next.count < value->count; ++next.count) {
        next.values[next.count] = strdup(string);
        if (next.values[next.count] == NULL) {
            x3d_internal_destroy_stream_identifiers(&next);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        string += strlen(string)+1;
    }
    if (current->values != authored->values) x3d_internal_destroy_stream_identifiers(current);
    *current = next;
    runtime->voices_prepared = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_replace_audio_clip(sulfur_x3d_runtime *runtime,uint32_t node,const char *field,
    const struct x3d_event_value *value)
{
    const struct x3d_route_node *route = &runtime->model->route_nodes[node];
    uint32_t index = x3d_internal_runtime_clip(runtime,route->definition);
    if (index == UINT32_MAX || runtime->model->audio_clips[index].kind > AUDIO_BUFFER)
        return SULFUR_STATUS_UNSUPPORTED;
    const struct x3d_audio_clip *authored = &runtime->model->audio_clips[index];
    struct x3d_runtime_clip *playback = &runtime->clips[index];
    struct x3d_audio_clip next = *authored;
    next.resource = NULL;
    next.encoded = NULL;
    next.encoded_size = 0;
    next.duration = -1;
    next.loop_first = next.loop_end = 0;
    size_t used = 0;
    for (uint32_t i = 0; i < runtime->model->audio_clip_count; ++i) {
        if (i != index) used += runtime->clips[i].replacement_bytes;
    }
    const size_t before = used;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (value->count != 0 && strcmp(field,"buffer") == 0) {
        if (authored->kind != AUDIO_BUFFER) return SULFUR_STATUS_UNSUPPORTED;
        const sulfur_x3d_field *channels = sulfur_x3d_find_field(route->document,route->document_node,"numberOfChannels");
        const sulfur_x3d_field *rate = sulfur_x3d_find_field(route->document,route->document_node,"sampleRate");
        sulfur_audio_buffer_view view = {0};
        const struct x3d_audio_clip *current = runtime_audio_clip(runtime,index);
        if (current->resource != NULL) sulfur_audio_resource_get_view(current->resource,&view);
        status = x3d_internal_audio_pcm_resource(value->values != NULL ? value->values : value->scalar,value->count,
            channels != NULL ? channels->value.integers[0] : current->resource != NULL ? (int32_t)view.format.channel_count : 1,
            rate != NULL ? rate->value.numbers[0] : current->resource != NULL ? (double)view.format.sample_rate :
                runtime->root->audio != NULL ? runtime->root->audio->config.sample_rate : 48000,&used,&next);
    } else if (value->count != 0) {
        if (value->count > X3D_URL_COUNT || value->bytes > X3D_URL_BYTES) return SULFUR_STATUS_INVALID_RANGE;
        const char *url = value->strings;
        for (size_t i = 0; i < value->count; ++i) {
            sulfur_asset_resource resource = {0};
            sulfur_asset_location location = {0};
            status = x3d_document_resolve_reference(route->document,route->document_node,url,
                X3D_AUDIO_SOURCE_BYTES,&resource,&location);
            if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_decode_audio_clip(NULL,&used,&resource,&next);
            sulfur_asset_resource_release(&resource);
            if (status == SULFUR_STATUS_SUCCESS || status == SULFUR_STATUS_ALLOCATION_FAILED) break;
            url += strlen(url)+1;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (next.duration > 0) {
        if (next.kind == AUDIO_BUFFER)
            x3d_internal_audio_buffer_loop(route->document,sulfur_x3d_get_node(route->document,route->document_node),&next);
        const double pitch = fabs(playback->pitch * exp2((next.kind == AUDIO_BUFFER ? playback->detune : 0) / 1200.0));
        if (pitch > 0) {
            bool accepted;
            status = x3d_internal_apply_time_input(runtime,node,"cycleInterval",next.duration/pitch,&accepted);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_resource_destroy(next.resource);
        free(next.encoded);
        return status;
    }
    x3d_internal_release_voices(runtime);
    sulfur_audio_resource_destroy(playback->replacement.resource);
    free(playback->replacement.encoded);
    playback->replacement = next;
    playback->replacement_bytes = used-before;
    playback->replaced = true;
    runtime->durations_announced = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_update_periodic_wave(sulfur_x3d_runtime *runtime,uint32_t node,
    const struct x3d_event_value *value)
{
    uint32_t clip = x3d_internal_runtime_clip(runtime,runtime->model->route_nodes[node].definition);
    if (clip == UINT32_MAX || runtime->model->audio_clips[clip].kind != AUDIO_OSCILLATOR)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    uint32_t selected = UINT32_MAX;
    if (value->count != 0) {
        uint32_t definition = value->nodes[0] - runtime->mapping.definition;
        for (uint32_t i = 0; i < runtime->model->audio_clip_count; ++i) {
            if (runtime->model->audio_clips[i].wave_definition == definition) {
                selected = i;
                break;
            }
        }
        if (selected == UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const struct x3d_audio_clip *wave = selected == UINT32_MAX ? &(const struct x3d_audio_clip){
        .waveform = SULFUR_AUDIO_OSCILLATOR_SINE} : &runtime->model->audio_clips[selected];
    for (uint32_t i = 0; i < runtime->voice_count; ++i) {
        struct x3d_runtime_voice *voice = &runtime->voices[i];
        struct x3d_runtime_graph *graph = voice->processing;
        const uint32_t count = graph == NULL ? 1 : graph->count;
        for (uint32_t j = 0; j < count; ++j) {
            struct x3d_runtime_voice *input = graph == NULL ? voice : graph->nodes[j].source;
            if (input == NULL || input->clip != clip || input->oscillator == NULL) continue;
            sulfur_audio_graph_collect(input->graph,NULL);
            sulfur_status status = wave->wave != NULL ? sulfur_audio_node_set_periodic_wave(input->oscillator,wave->wave) :
                sulfur_audio_node_set_oscillator(input->oscillator,wave->waveform);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    runtime->clips[clip].waveform_clip = selected;
    return SULFUR_STATUS_SUCCESS;
}

static void destroy_audio_voice(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice)
{
    if (voice->element != NULL && runtime->root->audio != NULL) {
        const struct x3d_runtime_audio *audio = runtime->root->audio;
        for (size_t i = 0; i < audio->output_count; ++i)
            (void)sulfur_scene_audio_detach(audio->outputs[i].bridge,voice->element);
    }
    sulfur_audio_element_destroy(voice->element);
    sulfur_audio_sound_destroy(voice->sound);
    sulfur_audio_graph_destroy(voice->graph);
    sulfur_audio_decoder_destroy(voice->decoder);
    sulfur_audio_buffer_destroy(voice->block);
    sulfur_audio_buffer_destroy(voice->stream_buffer);
    free(voice->mono);
    if (voice->processing != NULL) {
        runtime->root->audio->delay_bytes -= voice->processing->delay_bytes;
        for (uint32_t i = 0; i < voice->processing->count; ++i) {
            struct x3d_runtime_voice *input = voice->processing->nodes[i].source;
            if (input != NULL) {
                destroy_audio_voice(runtime,input);
                free(input);
            }
        }
        free(voice->processing);
    }
}

void x3d_internal_release_voices(sulfur_x3d_runtime *runtime)
{
    for (uint32_t i = 0; i < runtime->voice_count; ++i) destroy_audio_voice(runtime,&runtime->voices[i]);
    free(runtime->voices);
    runtime->voices = NULL;
    runtime->voice_count = 0;
    runtime->voices_prepared = false;
}

void x3d_internal_release_audio_output(sulfur_x3d_runtime *runtime)
{
    struct x3d_runtime_audio *audio = runtime->audio;
    sulfur_audio_renderer_group_destroy(audio->renderers);
    for (size_t i = 0; i < audio->output_count; ++i) {
        sulfur_scene_audio_destroy(audio->outputs[i].bridge);
        (void)sulfur_audio_renderer_set_output_gain(audio->outputs[i].renderer,1.f);
        if (audio->outputs[i].motion_owned)
            (void)sulfur_audio_renderer_disable_motion(audio->outputs[i].renderer);
        if (audio->outputs[i].reverb_owned)
            (void)sulfur_audio_renderer_set_reverb(audio->outputs[i].renderer,NULL);
    }
    sulfur_scene_acoustic_geometry_destroy(audio->acoustics);
    free(audio);
    runtime->audio = NULL;
}

static sulfur_status prepare_streamed_voice(const struct x3d_audio_clip *clip,struct x3d_runtime_voice *voice)
{
    sulfur_audio_decoder_information info;
    sulfur_status status = x3d_internal_open_audio_decoder(clip->encoded,clip->encoded_size,&voice->decoder,&info);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    voice->decoded_format = info.format;
    voice->decoded_format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    voice->decoded_format.layout = SULFUR_AUDIO_INTERLEAVED;
    const sulfur_audio_format mono = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,.layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = info.format.sample_rate,.channel_count = 1,.channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}};
    status = sulfur_audio_buffer_create(&voice->decoded_format,X3D_AUDIO_BLOCK_FRAMES,&voice->block);
    if (status == SULFUR_STATUS_SUCCESS) {
        voice->mono = malloc(X3D_AUDIO_BLOCK_FRAMES * sizeof(*voice->mono));
        if (voice->mono == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_audio_sound_create_stream(&mono,(size_t)info.format.sample_rate * X3D_AUDIO_STREAM_QUEUE_SECONDS,
            &voice->sound);
    return status;
}

static sulfur_status feed_voice(struct x3d_runtime_voice *voice,bool loop)
{
    sulfur_audio_source *stream = NULL;
    size_t writable = 0;
    sulfur_status status = sulfur_audio_sound_get_stream(voice->sound,&stream);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_source_stream_writable(stream,&writable);
    sulfur_audio_buffer_view block;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_buffer_get_view(voice->block,&block);
    bool rewound = false;
    while (status == SULFUR_STATUS_SUCCESS && writable > 0) {
        block.frames = writable < X3D_AUDIO_BLOCK_FRAMES ? writable : X3D_AUDIO_BLOCK_FRAMES;
        size_t read = 0;
        status = sulfur_audio_decoder_read(voice->decoder,&block,&read);
        if (status != SULFUR_STATUS_SUCCESS) break;
        if (read == 0) {
            if (!loop || rewound) {
                status = sulfur_audio_source_stream_end(stream);
                break;
            }
            status = sulfur_audio_decoder_seek(voice->decoder,0);
            rewound = true;
            continue;
        }
        rewound = false;
        block.frames = read;
        sulfur_audio_buffer_view_downmix_mono(&block,voice->mono);
        const sulfur_audio_buffer_view mono = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
            .layout = SULFUR_AUDIO_INTERLEAVED,.sample_rate = voice->decoded_format.sample_rate,.channel_count = 1,
            .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},.planes = {voice->mono},.frames = read};
        size_t written = 0;
        status = sulfur_audio_source_stream_write(stream,&mono,&written);
        writable -= written;
    }
    return status;
}

static sulfur_status restart_streamed_voice(struct x3d_runtime_voice *voice,uint64_t frame)
{
    sulfur_audio_source *stream = NULL;
    sulfur_status status = sulfur_audio_sound_get_stream(voice->sound,&stream);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_decoder_seek(voice->decoder,frame);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_source_stream_clear(stream);
    return status;
}

static sulfur_status microphone_generate(void *stream,uint64_t frame,const sulfur_audio_buffer_view *destination,
    size_t *generated)
{
    (void)frame;
    sulfur_status status = sulfur_audio_stream_read(stream,destination,generated);
    if (status == SULFUR_STATUS_SUCCESS && *generated < destination->frames) {
        sulfur_audio_buffer_view silence;
        status = sulfur_audio_buffer_view_slice(destination,*generated,destination->frames-*generated,&silence);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_buffer_view_silence(&silence);
        if (status == SULFUR_STATUS_SUCCESS) *generated = destination->frames;
    }
    return status;
}

static sulfur_status prepare_oscillator(const struct x3d_audio_clip *clip,const struct x3d_runtime_clip *playback,
    uint32_t sample_rate,struct x3d_runtime_voice *voice)
{
    const sulfur_audio_graph_description desc = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_PLANAR,.sample_rate = sample_rate,.channel_count = 1,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},.node_capacity = 2,.connection_capacity = 1};
    sulfur_status status = sulfur_audio_graph_create(&desc,&voice->graph);
    sulfur_audio_node *output;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_graph_get_output(voice->graph,&output);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_graph_create_oscillator(voice->graph,
        clip->wave != NULL ? SULFUR_AUDIO_OSCILLATOR_SINE : clip->waveform,&voice->oscillator);
    if (status == SULFUR_STATUS_SUCCESS && clip->wave != NULL)
        status = sulfur_audio_node_set_periodic_wave(voice->oscillator,clip->wave);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_audio_node_set_param(voice->oscillator,SULFUR_AUDIO_PARAM_FREQUENCY,playback->frequency);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_audio_node_set_param(voice->oscillator,SULFUR_AUDIO_PARAM_DETUNE,playback->detune);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_node_connect(voice->oscillator,0,output,0);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_node_start(voice->oscillator,0);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_audio_sound_create_generator(&desc.format,sulfur_audio_graph_generate,voice->graph,&voice->sound);
    return status;
}

static void audio_runtime_diagnostic(sulfur_x3d_runtime *runtime,uint32_t definition,const char *field,const char *reason,
    sulfur_x3d_diagnostic_kind kind)
{
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        if (runtime->model->route_nodes[i].definition == definition + runtime->mapping.definition) {
            x3d_internal_runtime_diagnostic(runtime,i,kind,field,NULL,reason);
            return;
        }
    }
}

static bool audio_output_owner(const sulfur_x3d_runtime *runtime,uint32_t occurrence,struct x3d_runtime_voice *voice,
    uint32_t *emitter)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    *emitter = occurrence;
    voice->source = voice->destination = UINT32_MAX;
    for (uint32_t parent = sulfur_scene_instance_parent(runtime->instance,occurrence); parent != UINT32_MAX;
         parent = sulfur_scene_instance_parent(runtime->instance,parent)) {
        uint32_t definition;
        if (sulfur_scene_get_occurrence_definition(asset,parent,&definition) != SULFUR_STATUS_SUCCESS) break;
        const uint32_t group = x3d_internal_runtime_sound(runtime,definition);
        if (group == UINT32_MAX) continue;
        if (runtime->sounds[group].processor.kind != 0) return false;
        if (runtime->sounds[group].destination) {
            voice->destination = group;
            break;
        }
        if (voice->source == UINT32_MAX) {
            voice->source = group;
            *emitter = parent;
        }
    }
    return voice->source != UINT32_MAX || voice->destination != UINT32_MAX;
}

static sulfur_status validate_audio_output(sulfur_x3d_runtime *runtime,const struct x3d_runtime_voice *voice,
    sulfur_audio_layout *layout,bool *available)
{
    struct x3d_runtime_audio *audio = runtime->root->audio;
    *available = false;
    sulfur_status status = sulfur_audio_renderer_get_layout(audio->config.renderer,layout);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (voice->destination != UINT32_MAX) {
        const struct x3d_sound *destination = &runtime->sounds[voice->destination];
        const char *mismatch = destination_mismatch(audio,destination,layout);
        if (mismatch != NULL) {
            audio_runtime_diagnostic(runtime,destination->definition,mismatch,
                "The host renderer does not match the authored audio destination",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY);
            return SULFUR_STATUS_SUCCESS;
        }
    }
    if (voice->source != UINT32_MAX && runtime->sounds[voice->source].hrtf) {
        bool binaural;
        status = sulfur_audio_renderer_is_binaural(audio->config.renderer,&binaural);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (!binaural) audio_runtime_diagnostic(runtime,runtime->sounds[voice->source].definition,"enableHRTF",
            "The host supplied a speaker renderer without an HRTF",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY);
    }
    *available = true;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_audio_input(sulfur_x3d_runtime *runtime,uint32_t clip_index,uint32_t occurrence,
    struct x3d_runtime_voice *voice)
{
    struct x3d_runtime_audio *audio = runtime->root->audio;
    const struct x3d_audio_clip *clip = runtime_audio_clip(runtime,clip_index);
    const struct x3d_runtime_clip *playback = &runtime->clips[clip_index];
    voice->clip = clip_index;
    if (clip->kind == AUDIO_LISTENER || (clip->kind <= AUDIO_BUFFER && !x3d_internal_audio_clip_loaded(clip)))
        return SULFUR_STATUS_SUCCESS;
    sulfur_status status = sulfur_time_sensor_find(runtime->instance,occurrence,&voice->sensor);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (clip->kind == AUDIO_OSCILLATOR) {
        const struct x3d_audio_clip *waveform = playback->waveform_clip != UINT32_MAX ?
            &runtime->model->audio_clips[playback->waveform_clip] : &(const struct x3d_audio_clip){
                .waveform = SULFUR_AUDIO_OSCILLATOR_SINE};
        status = prepare_oscillator(waveform,playback,audio->config.sample_rate,voice);
    } else if (clip->kind == AUDIO_MICROPHONE || clip->kind == AUDIO_STREAM) {
        sulfur_audio_stream *capture = NULL;
        size_t readable;
        sulfur_audio_format format;
        if (clip->kind == AUDIO_STREAM && audio->config.resolve_stream != NULL) {
            status = audio->config.resolve_stream(audio->config.stream_user,false,NULL,
                (const char *const *)playback->identifiers.values,playback->identifiers.count,&capture);
        } else if (clip->kind == AUDIO_MICROPHONE && audio->config.capture != NULL) {
            status = audio->config.capture(audio->config.capture_user,clip->device,&capture);
        } else status = SULFUR_STATUS_UNSUPPORTED;
        if (status != SULFUR_STATUS_SUCCESS || sulfur_audio_stream_readable(capture,&readable) != SULFUR_STATUS_SUCCESS) {
            audio_runtime_diagnostic(runtime,clip->definition,clip->kind == AUDIO_STREAM ? "streamIdentifier" : "mediaDeviceID",
                "The host did not supply a readable audio stream",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY);
            return SULFUR_STATUS_SUCCESS;
        }
        status = sulfur_audio_stream_get_format(capture,&format);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_sound_create_generator(&format,microphone_generate,capture,&voice->sound);
    } else {
        status = clip->resource != NULL ? sulfur_audio_sound_create(clip->resource,&voice->sound) :
            prepare_streamed_voice(clip,voice);
        const float pitch = clip->kind == AUDIO_BUFFER ? playback->pitch * exp2f(playback->detune / 1200.f) : playback->pitch;
        if (status == SULFUR_STATUS_SUCCESS)
            status = clip->kind == AUDIO_BUFFER ? sulfur_audio_sound_set_playback_rate(voice->sound,pitch) :
                sulfur_audio_sound_set_pitch(voice->sound,pitch);
        if (status == SULFUR_STATUS_SUCCESS && clip->kind == AUDIO_BUFFER)
            status = sulfur_audio_sound_set_loop_region(voice->sound,clip->loop_first,clip->loop_end);
        if (status == SULFUR_STATUS_SUCCESS && voice->decoder == NULL)
            status = sulfur_audio_sound_set_looping(voice->sound,playback->loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_sound_set_sample_rate(voice->sound,audio->config.sample_rate);
    return status;
}

static sulfur_status attach_audio_output(sulfur_x3d_runtime *runtime,uint32_t occurrence,struct x3d_runtime_voice *voice)
{
    sulfur_audio_format format;
    sulfur_status status = sulfur_audio_sound_get_format(voice->sound,&format);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = voice->source != UINT32_MAX && format.channel_count == 1 ?
            sulfur_audio_element_create_object_based(voice->sound,&voice->element) :
            sulfur_audio_element_create_spatial_channels(voice->sound,&voice->element);
    }
    const sulfur_scene_audio_emitter properties = sound_emitter(runtime,voice);
    const struct x3d_runtime_audio *audio = runtime->root->audio;
    for (size_t i = 0; i < audio->output_count && status == SULFUR_STATUS_SUCCESS; ++i)
        status = sulfur_scene_audio_attach(audio->outputs[i].bridge,occurrence,voice->element,&properties);
    return status;
}

static sulfur_status prepare_voice(sulfur_x3d_runtime *runtime,uint32_t clip,uint32_t occurrence,
    struct x3d_runtime_voice *voice)
{
    uint32_t emitter;
    *voice = (struct x3d_runtime_voice){0};
    if (!audio_output_owner(runtime,occurrence,voice,&emitter)) return SULFUR_STATUS_SUCCESS;
    sulfur_audio_layout layout;
    bool available;
    sulfur_status status = validate_audio_output(runtime,voice,&layout,&available);
    if (status == SULFUR_STATUS_SUCCESS && available) status = prepare_audio_input(runtime,clip,occurrence,voice);
    if (status == SULFUR_STATUS_SUCCESS && voice->sound != NULL) status = attach_audio_output(runtime,emitter,voice);
    return status;
}

static sulfur_status create_audio_processor(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice,
    struct x3d_graph_node *entry,const struct x3d_audio_processor *processor)
{
    struct x3d_runtime_graph *processing = voice->processing;
    sulfur_audio_graph *graph = voice->graph;
    const uint32_t capacity = processing->channel_capacity;
    sulfur_audio_channel_configuration channels = processor->channels;
    sulfur_status status;
    switch (processor->kind) {
    case SULFUR_AUDIO_NODE_GAIN:
        status = sulfur_audio_graph_create_gain(graph,&entry->node);
        break;
    case SULFUR_AUDIO_NODE_DELAY: {
        struct x3d_runtime_audio *audio = runtime->root->audio;
        const double sample_rate = audio->config.sample_rate;
        const double maximum = fmax(processor->max_delay,1 / sample_rate);
        const double frames = ceil(maximum * sample_rate) + SULFUR_AUDIO_GRAPH_BLOCK_FRAMES + 2;
        const double bytes = frames * capacity * sizeof(float);
        if (bytes > X3D_AUDIO_DELAY_BYTES - audio->delay_bytes) return SULFUR_STATUS_INVALID_RANGE;
        status = sulfur_audio_graph_create_delay(graph,maximum,&entry->node);
        if (status == SULFUR_STATUS_SUCCESS) {
            processing->delay_bytes += (size_t)bytes;
            audio->delay_bytes += (size_t)bytes;
            status = sulfur_audio_node_set_param(entry->node,SULFUR_AUDIO_PARAM_DELAY_TIME,(float)processor->delay);
        }
        break;
    }
    case SULFUR_AUDIO_NODE_BIQUAD:
        status = sulfur_audio_graph_create_biquad(graph,processor->filter,&entry->node);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_param(entry->node,SULFUR_AUDIO_PARAM_FREQUENCY,processor->frequency);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_param(entry->node,SULFUR_AUDIO_PARAM_DETUNE,processor->detune);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_param(entry->node,SULFUR_AUDIO_PARAM_Q,processor->quality);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_param(entry->node,SULFUR_AUDIO_PARAM_GAIN,processor->gain);
        break;
    case SULFUR_AUDIO_NODE_CONVOLVER: {
        if (channels.mode == SULFUR_AUDIO_CHANNELS_MAX) channels.mode = SULFUR_AUDIO_CHANNELS_CLAMPED_MAX;
        status = sulfur_audio_graph_create_convolver(graph,&entry->node);
        if (status == SULFUR_STATUS_SUCCESS && processor->impulse_replaced) {
            status = sulfur_audio_node_set_convolver(entry->node,processor->impulse,processor->normalize);
            break;
        }
        if (status != SULFUR_STATUS_SUCCESS || processor->sample_count == 0) break;
        const sulfur_audio_buffer_view view = {
            .format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,.layout = SULFUR_AUDIO_PLANAR,
                .sample_rate = runtime->root->audio->config.sample_rate,.channel_count = 1,
                .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},
            .frames = processor->sample_count,.planes = {processor->samples},
        };
        sulfur_audio_resource *impulse = NULL;
        status = sulfur_audio_resource_create(&view,&impulse);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_convolver(entry->node,impulse,processor->normalize);
        sulfur_audio_resource_destroy(impulse);
        break;
    }
    case SULFUR_AUDIO_NODE_COMPRESSOR:
        status = sulfur_audio_graph_create_compressor(graph,&entry->node);
        for (size_t i = 0; i < sizeof(x3d_internal_compressor_parameters)/sizeof(*x3d_internal_compressor_parameters) &&
            status == SULFUR_STATUS_SUCCESS; ++i)
            status = sulfur_audio_node_set_param(entry->node,x3d_internal_compressor_parameters[i],processor->dynamics[i]);
        if (channels.mode == SULFUR_AUDIO_CHANNELS_MAX) channels.mode = SULFUR_AUDIO_CHANNELS_CLAMPED_MAX;
        break;
    case SULFUR_AUDIO_NODE_WAVESHAPER:
        status = sulfur_audio_graph_create_waveshaper(graph,&entry->node);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_node_set_waveshaper_curve(entry->node,processor->samples,processor->sample_count);
        if (status == SULFUR_STATUS_SUCCESS && processor->oversample > 1)
            status = sulfur_audio_node_set_waveshaper_oversample(entry->node,processor->oversample);
        break;
    case SULFUR_AUDIO_NODE_ANALYSER:
        status = sulfur_audio_graph_create_analyser(graph,&entry->node);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_node_set_analyser(entry->node,&processor->analyser);
        break;
    case SULFUR_AUDIO_NODE_CHANNEL_MERGER:
        entry->channels = processor->input_count != 0 ? processor->input_count : 1;
        status = sulfur_audio_graph_create_merger(graph,entry->channels,&entry->node);
        channels.channel_count = 1;
        channels.mode = SULFUR_AUDIO_CHANNELS_EXPLICIT;
        break;
    case SULFUR_AUDIO_NODE_CHANNEL_SPLITTER:
        entry->channels = processor->output_count != 0 ? processor->output_count : capacity;
        status = sulfur_audio_graph_create_splitter(graph,entry->channels,&entry->node);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_graph_create_gain(graph,&entry->gain);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_node_connect(entry->gain,0,entry->node,0);
        entry->input = entry->gain;
        break;
    case SULFUR_AUDIO_NODE_CHANNEL_SELECTOR:
        entry->channels = 1;
        status = sulfur_audio_graph_create_selector(graph,processor->selected_channel < capacity ?
            processor->selected_channel : capacity-1,&entry->node);
        break;
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (entry->input == NULL) entry->input = entry->node;
    status = sulfur_audio_node_set_channel_configuration(entry->input,&channels);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    entry->output = entry->node;
    if (processor->kind == SULFUR_AUDIO_NODE_GAIN) entry->gain = entry->node;
    else if (processor->kind != SULFUR_AUDIO_NODE_CHANNEL_SPLITTER && processor->kind != SULFUR_AUDIO_NODE_BIQUAD) {
        status = sulfur_audio_graph_create_gain(graph,&entry->gain);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_node_connect(entry->node,0,entry->gain,0);
        entry->output = entry->gain;
    }
    return status;
}

static sulfur_status connect_splitter_outputs(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice,
    struct x3d_graph_node *entry)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    for (uint32_t i = 0; i < runtime->model->sound_count; ++i) {
        const struct x3d_sound *split = &runtime->sounds[i];
        const struct x3d_audio_processor *processor = &split->processor;
        for (uint32_t port = 0; port < processor->output_count; ++port) {
            if (processor->outputs[port] + runtime->mapping.definition != entry->definition) continue;
            const uint32_t occurrence = sulfur_scene_next_occurrence(asset,
                split->definition + runtime->mapping.definition,UINT32_MAX);
            if (occurrence == UINT32_MAX) continue;
            struct x3d_graph_node *upstream;
            sulfur_status status = compile_audio_node(runtime,voice,occurrence,&upstream);
            if (status == SULFUR_STATUS_SUCCESS && upstream->node != NULL)
                status = sulfur_audio_node_connect(upstream->node,port,entry->input,0);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status connect_audio_input(const sulfur_x3d_runtime *runtime,sulfur_audio_graph *graph,
    const struct x3d_graph_node *from,sulfur_audio_node *to,uint32_t port)
{
    if (from->output == NULL) return SULFUR_STATUS_SUCCESS;
    if (from->group != UINT32_MAX &&
        runtime->sounds[from->group].processor.kind == SULFUR_AUDIO_NODE_CHANNEL_SPLITTER) {
        sulfur_audio_node *merger;
        sulfur_status status = sulfur_audio_graph_create_merger(graph,from->channels,&merger);
        for (uint32_t channel = 0; channel < from->channels && status == SULFUR_STATUS_SUCCESS; ++channel)
            status = sulfur_audio_node_connect(from->node,channel,merger,channel);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        return sulfur_audio_node_connect(merger,0,to,port);
    }
    return sulfur_audio_node_connect(from->output,0,to,port);
}

static sulfur_status compile_audio_node(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice,uint32_t occurrence,
    struct x3d_graph_node **result)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    struct x3d_runtime_graph *graph = voice->processing;
    uint32_t definition;
    sulfur_status status = sulfur_scene_get_occurrence_definition(asset,occurrence,&definition);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t i = 0; i < graph->count; ++i) {
        if (graph->nodes[i].definition != definition) continue;
        *result = &graph->nodes[i];
        return graph->nodes[i].node == NULL && graph->nodes[i].compiling ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
    }
    if (graph->count == X3D_AUDIO_GRAPH_NODES) return SULFUR_STATUS_INVALID_RANGE;
    struct x3d_graph_node *entry = &graph->nodes[graph->count++];
    *entry = (struct x3d_graph_node){.definition = definition,.occurrence = occurrence,
        .group = x3d_internal_runtime_sound(runtime,definition),.compiling = true,.channels = 1};
    const uint32_t clip = x3d_internal_runtime_clip(runtime,definition);
    if (clip != UINT32_MAX) {
        entry->source = calloc(1,sizeof(*entry->source));
        if (entry->source == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        status = prepare_audio_input(runtime,clip,occurrence,entry->source);
        if (status == SULFUR_STATUS_SUCCESS && entry->source->sound != NULL) {
            sulfur_audio_format format;
            status = sulfur_audio_sound_get_format(entry->source->sound,&format);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_audio_sound_set_gain(entry->source->sound,runtime->clips[clip].gain);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_audio_graph_create_sound(voice->graph,entry->source->sound,&entry->node);
            if (status == SULFUR_STATUS_SUCCESS) {
                entry->channels = format.channel_count;
                entry->output = entry->node;
            }
        }
    } else if (entry->group != UINT32_MAX) {
        const struct x3d_audio_processor *processor = &runtime->sounds[entry->group].processor;
        status = create_audio_processor(runtime,voice,entry,processor);
        const bool merger = processor->kind == SULFUR_AUDIO_NODE_CHANNEL_MERGER;
        uint32_t port = 0, widest = 1;
        for (uint32_t child = sulfur_scene_next_child(asset,occurrence,UINT32_MAX);
             child != UINT32_MAX && status == SULFUR_STATUS_SUCCESS;
             child = sulfur_scene_next_child(asset,occurrence,child)) {
            uint32_t child_definition;
            status = sulfur_scene_get_occurrence_definition(asset,child,&child_definition);
            if (status != SULFUR_STATUS_SUCCESS) break;
            bool output = false;
            for (uint32_t j = 0; j < processor->output_count; ++j)
                output |= processor->outputs[j]+runtime->mapping.definition == child_definition;
            if (output) continue;
            struct x3d_graph_node *input;
            status = compile_audio_node(runtime,voice,child,&input);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = connect_audio_input(runtime,voice->graph,input,entry->input,port);
                if (input->channels > widest) widest = input->channels;
            }
            if (merger) ++port;
        }
        for (uint32_t j = 0; j < processor->feedback_count && status == SULFUR_STATUS_SUCCESS; ++j) {
            uint32_t input_definition = processor->feedback_inputs[j]+runtime->mapping.definition;
            uint32_t target = sulfur_scene_next_occurrence(asset,input_definition,UINT32_MAX);
            if (target == UINT32_MAX) continue;
            struct x3d_graph_node *input;
            status = compile_audio_node(runtime,voice,target,&input);
            if (status == SULFUR_STATUS_SUCCESS)
                status = connect_audio_input(runtime,voice->graph,input,entry->input,merger ? port++ : 0);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = connect_splitter_outputs(runtime,voice,entry);
        if (processor->kind == SULFUR_AUDIO_NODE_CHANNEL_SPLITTER && processor->output_count == 0) {
            entry->channels = widest;
        } else if (x3d_internal_audio_processor_timed(processor->kind)) {
            const sulfur_audio_channel_configuration *config = &processor->channels;
            entry->channels = config->mode == SULFUR_AUDIO_CHANNELS_EXPLICIT ||
                (config->mode == SULFUR_AUDIO_CHANNELS_CLAMPED_MAX && widest > config->channel_count) ?
                config->channel_count : widest;
        }
    }
    entry->compiling = false;
    *result = entry;
    return status;
}

static uint32_t audio_graph_capacity(const sulfur_x3d_runtime *runtime,uint32_t channels)
{
    uint32_t capacity = channels > 8 ? channels : 8;
    for (uint32_t i = 0; i < runtime->model->audio_clip_count; ++i) {
        const struct x3d_audio_clip *clip = &runtime->model->audio_clips[i];
        sulfur_audio_buffer_view view;
        if (clip->resource != NULL && sulfur_audio_resource_get_view(clip->resource,&view) == SULFUR_STATUS_SUCCESS &&
            view.format.channel_count > capacity) capacity = view.format.channel_count;
        if ((clip->kind == AUDIO_MICROPHONE && runtime->root->audio->config.capture != NULL) ||
            (clip->kind == AUDIO_STREAM && runtime->root->audio->config.resolve_stream != NULL))
            capacity = SULFUR_AUDIO_MAX_CHANNELS;
    }
    for (uint32_t i = 0; i < runtime->model->sound_count; ++i) {
        const struct x3d_audio_processor *processor = &runtime->sounds[i].processor;
        if (processor->output_count > capacity) capacity = processor->output_count;
        if (processor->kind == SULFUR_AUDIO_NODE_CHANNEL_MERGER && processor->input_count > capacity)
            capacity = processor->input_count;
    }
    return capacity;
}

static sulfur_status generate_audio_graph(void *user,uint64_t frame,const sulfur_audio_buffer_view *destination,
    size_t *frames_generated)
{
    const struct x3d_runtime_graph *processing = user;
    if (frame > UINT64_MAX-processing->frame_origin) return SULFUR_STATUS_INVALID_RANGE;
    return sulfur_audio_graph_generate(processing->graph,processing->frame_origin+frame,destination,frames_generated);
}

static sulfur_status prepare_audio_graph(sulfur_x3d_runtime *runtime,uint32_t occurrence,struct x3d_runtime_voice *voice)
{
    uint32_t emitter;
    *voice = (struct x3d_runtime_voice){.clip = UINT32_MAX};
    const bool output = audio_output_owner(runtime,occurrence,voice,&emitter);
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    uint32_t definition;
    sulfur_status status = sulfur_scene_get_occurrence_definition(asset,occurrence,&definition);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const uint32_t group = x3d_internal_runtime_sound(runtime,definition);
    const struct x3d_sound *node = &runtime->sounds[group];
    if (!output && !node->stream_destination) return SULFUR_STATUS_SUCCESS;
    sulfur_audio_graph_description desc = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,.layout = SULFUR_AUDIO_PLANAR,
        .sample_rate = runtime->root->audio->config.sample_rate},
        .node_capacity = X3D_AUDIO_GRAPH_NODES*3,.connection_capacity = X3D_AUDIO_GRAPH_NODES*8};
    if (node->stream_destination) {
        struct x3d_runtime_audio *audio = runtime->root->audio;
        size_t writable;
        if (audio->config.resolve_stream == NULL ||
            audio->config.resolve_stream(audio->config.stream_user,true,node->device,
                (const char *const *)node->identifiers.values,node->identifiers.count,&voice->stream) != SULFUR_STATUS_SUCCESS ||
            sulfur_audio_stream_writable(voice->stream,&writable) != SULFUR_STATUS_SUCCESS) {
            audio_runtime_diagnostic(runtime,node->definition,"streamIdentifier","The host did not supply a writable audio stream",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY);
            return SULFUR_STATUS_SUCCESS;
        }
        status = sulfur_audio_stream_get_format(voice->stream,&desc.format);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (desc.format.sample_rate != audio->config.sample_rate) {
            audio_runtime_diagnostic(runtime,node->definition,"streamIdentifier","The output stream sample rate differs from the X3D Audio graph",
                SULFUR_X3D_DIAGNOSTIC_DEPENDENCY);
            return SULFUR_STATUS_SUCCESS;
        }
        voice->stream_frame = audio_frame(audio,runtime->root->time);
        status = sulfur_audio_buffer_create(&desc.format,SULFUR_AUDIO_GRAPH_BLOCK_FRAMES,&voice->stream_buffer);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    } else {
        sulfur_audio_layout layout;
        bool available;
        status = validate_audio_output(runtime,voice,&layout,&available);
        if (status != SULFUR_STATUS_SUCCESS || !available) return status;
        if (voice->source != UINT32_MAX && runtime->sounds[voice->source].emitter.spatialize) {
            status = sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_MONO,&layout);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        desc.format.channel_count = layout.speaker_count;
        for (uint32_t i = 0; i < layout.speaker_count; ++i) desc.format.channels[i] = layout.speakers[i].channel;
    }
    desc.channel_capacity = audio_graph_capacity(runtime,desc.format.channel_count);
    voice->processing = calloc(1,sizeof(*voice->processing));
    if (voice->processing == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    voice->processing->channel_capacity = desc.channel_capacity;
    status = sulfur_audio_graph_create(&desc,&voice->graph);
    struct x3d_graph_node *root;
    if (status == SULFUR_STATUS_SUCCESS) status = compile_audio_node(runtime,voice,occurrence,&root);
    sulfur_audio_node *sink;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_graph_get_output(voice->graph,&sink);
    if (status == SULFUR_STATUS_SUCCESS && node->stream_destination) {
        const sulfur_audio_channel_configuration channels = {.channel_count = desc.format.channel_count,
            .mode = SULFUR_AUDIO_CHANNELS_EXPLICIT,.interpretation = node->processor.channels.interpretation};
        status = sulfur_audio_node_set_channel_configuration(sink,&channels);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const struct x3d_audio_processor *processor = &runtime->sounds[root->group].processor;
        if (processor->output_count != 0) {
            const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
            for (uint32_t i = 0; i < processor->output_count && status == SULFUR_STATUS_SUCCESS; ++i) {
                const uint32_t target = sulfur_scene_next_occurrence(asset,
                    processor->outputs[i]+runtime->mapping.definition,UINT32_MAX);
                if (target == UINT32_MAX) continue;
                struct x3d_graph_node *out;
                status = compile_audio_node(runtime,voice,target,&out);
                if (status == SULFUR_STATUS_SUCCESS) status = connect_audio_input(runtime,voice->graph,out,sink,0);
            }
        } else status = connect_audio_input(runtime,voice->graph,root,sink,0);
    }
    if (node->stream_destination) {
        if (status == SULFUR_STATUS_SUCCESS) root->channels = desc.format.channel_count;
        return status;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        voice->processing->graph = voice->graph;
        voice->processing->frame_origin = audio_frame(runtime->root->audio,runtime->root->time);
        status = sulfur_audio_sound_create_generator(&desc.format,generate_audio_graph,voice->processing,&voice->sound);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_sound_start(voice->sound,voice->processing->frame_origin);
    if (status == SULFUR_STATUS_SUCCESS) status = attach_audio_output(runtime,emitter,voice);
    return status;
}

static void audio_capacity_diagnostic(sulfur_x3d_runtime *runtime)
{
    struct x3d_runtime_audio *audio = runtime->root->audio;
    if (audio->capacity_reported) return;
    sulfur_x3d_document_diagnostic diagnostic;
    x3d_internal_conversion_diagnostic(&diagnostic,SULFUR_X3D_DIAGNOSTIC_LIMIT,NULL,NULL,
        "More audio outputs than the runtime or renderer can hold");
    snprintf(diagnostic.node,sizeof(diagnostic.node),"Sound");
    x3d_internal_record_runtime_diagnostic(runtime->root,&diagnostic);
    audio->capacity_reported = true;
}

static int compare_voice_priority(const void *left,const void *right)
{
    const struct x3d_voice_candidate *a = left, *b = right;
    if (a->stream != b->stream) return a->stream ? -1 : 1;
    if (a->active != b->active) return a->active ? -1 : 1;
    if (a->priority != b->priority) return a->priority > b->priority ? -1 : 1;
    if (a->priority > 0.5f && a->start != b->start) return a->start > b->start ? -1 : 1;
    if (a->intensity != b->intensity) return a->intensity > b->intensity ? -1 : 1;
    return (a->occurrence > b->occurrence) - (a->occurrence < b->occurrence);
}

static struct x3d_voice_candidate rank_voice(const sulfur_x3d_runtime *runtime,uint32_t index,
    uint32_t occurrence,uint32_t definition,bool processed,const sulfur_audio_listener *listener)
{
    struct x3d_voice_candidate candidate = {.definition = definition,.index = index,.occurrence = occurrence,
        .processed = processed,.active = true};
    struct x3d_runtime_voice owner = {.clip = processed ? UINT32_MAX : index};
    uint32_t emitter;
    if (!audio_output_owner(runtime,occurrence,&owner,&emitter)) return candidate;
    if (owner.destination != UINT32_MAX) candidate.active = runtime->sounds[owner.destination].enabled;
    if (owner.source != UINT32_MAX) {
        const struct x3d_sound *source = &runtime->sounds[owner.source];
        candidate.priority = source->priority;
        candidate.active = candidate.active && source->enabled;
        const sulfur_scene_audio_emitter properties = sound_emitter(runtime,&owner);
        sulfur_audio_sound_spatial spatial;
        bool visible;
        if (sulfur_scene_audio_emitter_spatial(runtime->root->audio->bridge,emitter,&properties,
            &spatial,&visible) == SULFUR_STATUS_SUCCESS) {
            float attenuation = 1.f;
            if (spatial.spatialize) (void)sulfur_audio_listener_attenuation(listener,&spatial,&attenuation);
            candidate.active = candidate.active && visible;
            candidate.intensity = source->intensity*attenuation;
        }
    }
    uint32_t sensor;
    sulfur_time_sensor_state state;
    if (sulfur_time_sensor_find(runtime->instance,occurrence,&sensor) == SULFUR_STATUS_SUCCESS &&
        sulfur_time_sensor_get(runtime->instance,sensor,&state) == SULFUR_STATUS_SUCCESS) {
        candidate.active = candidate.active && state.active && !state.paused;
        candidate.start = state.inputs.start_time;
    }
    return candidate;
}

static sulfur_status prepare_voices(sulfur_x3d_runtime *runtime,const sulfur_audio_listener *listener)
{
    const sulfur_x3d *model = runtime->model;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    struct x3d_voice_candidate *candidates = NULL;
    size_t count = 0, allocated = 0, streams = 0;
    const size_t capacity = runtime->root->audio->voice_capacity;
    const uint32_t definitions = model->audio_clip_count + model->sound_count;
    for (uint32_t i = 0; i < definitions; ++i) {
        const bool processed = i >= model->audio_clip_count;
        const uint32_t index = processed ? i-model->audio_clip_count : i;
        uint32_t definition;
        if (processed) {
            if (model->sounds[index].processor.kind == 0) continue;
            definition = model->sounds[index].definition;
        } else {
            const struct x3d_audio_clip *source = runtime_audio_clip(runtime,index);
            if (source->kind == AUDIO_LISTENER || (source->kind <= AUDIO_BUFFER && !x3d_internal_audio_clip_loaded(source))) continue;
            definition = source->definition;
        }
        definition += runtime->mapping.definition;
        for (uint32_t o = sulfur_scene_next_occurrence(asset,definition,UINT32_MAX); o != UINT32_MAX;
            o = sulfur_scene_next_occurrence(asset,definition,o)) {
            struct x3d_runtime_voice owner;
            uint32_t emitter;
            if ((!processed || !model->sounds[index].stream_destination) &&
                !audio_output_owner(runtime,o,&owner,&emitter)) continue;
            if (count == allocated) {
                const size_t next_size = allocated == 0 ? 16 : 2*allocated;
                struct x3d_voice_candidate *next = realloc(candidates,next_size*sizeof(*next));
                if (next == NULL) {
                    free(candidates);
                    return SULFUR_STATUS_ALLOCATION_FAILED;
                }
                allocated = next_size;
                candidates = next;
            }
            const bool stream = processed && model->sounds[index].stream_destination;
            candidates[count++] = (struct x3d_voice_candidate){.definition = definition,.index = index,
                .occurrence = o,.processed = processed,.stream = stream};
            if (stream) ++streams;
        }
    }
    runtime->priority_saturated = count-streams > capacity;
    if (runtime->priority_saturated) {
        audio_capacity_diagnostic(runtime);
        for (size_t i = 0; i < count; ++i) {
            struct x3d_voice_candidate *entry = &candidates[i];
            if (entry->stream) continue;
            *entry = rank_voice(runtime,entry->index,entry->occurrence,entry->definition,entry->processed,listener);
        }
        qsort(candidates,count,sizeof(*candidates),compare_voice_priority);
    }
    const size_t selected = runtime->priority_saturated ? capacity+streams : count;
    if (selected == 0) {
        free(candidates);
        runtime->voices_prepared = true;
        return SULFUR_STATUS_SUCCESS;
    }
    if (runtime->voices_prepared && runtime->voice_count == selected) {
        bool unchanged = true;
        for (size_t i = 0; i < selected && unchanged; ++i)
            unchanged = runtime->voices[i].occurrence == candidates[i].occurrence;
        if (unchanged) {
            free(candidates);
            return SULFUR_STATUS_SUCCESS;
        }
    }
    struct x3d_runtime_voice *voices = calloc(selected,sizeof(*voices));
    if (voices == NULL) {
        free(candidates);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t i = 0; i < runtime->voice_count; ++i) {
        struct x3d_runtime_voice *voice = &runtime->voices[i];
        bool kept = false;
        for (size_t j = 0; j < selected && !kept; ++j) {
            if (candidates[j].occurrence == voice->occurrence) {
                voices[j] = *voice;
                kept = true;
            }
        }
        if (!kept) destroy_audio_voice(runtime,voice);
    }
    free(runtime->voices);
    runtime->voices = voices;
    runtime->voice_count = 0;
    runtime->voices_prepared = true;
    runtime->voice_revision = sulfur_scene_instance_structure_revision(runtime->instance);
    sulfur_status result = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; i < selected; ++i) {
        struct x3d_runtime_voice *voice = &voices[i];
        const struct x3d_voice_candidate *candidate = &candidates[i];
        if (voice->sound == NULL && voice->graph == NULL && result == SULFUR_STATUS_SUCCESS) {
            sulfur_status status = candidate->processed ? prepare_audio_graph(runtime,candidate->occurrence,voice) :
                prepare_voice(runtime,candidate->index,candidate->occurrence,voice);
            if (status != SULFUR_STATUS_SUCCESS) {
                destroy_audio_voice(runtime,voice);
                *voice = (struct x3d_runtime_voice){0};
                if (candidate->processed && (status == SULFUR_STATUS_INVALID_RANGE ||
                    status == SULFUR_STATUS_INVALID_ARGUMENT || status == SULFUR_STATUS_UNSUPPORTED)) {
                    audio_runtime_diagnostic(runtime,candidate->definition-runtime->mapping.definition,"children",
                        "Audio graph has an invalid, cyclic, or oversized processing branch",
                SULFUR_X3D_DIAGNOSTIC_STRUCTURE);
                } else if (status == SULFUR_STATUS_RESOURCE_BUSY) {
                    audio_capacity_diagnostic(runtime);
                } else result = status;
            }
        }
        if (voice->sound != NULL || (voice->stream != NULL && voice->graph != NULL)) {
            voice->occurrence = candidate->occurrence;
            voices[runtime->voice_count++] = *voice;
        }
    }
    free(candidates);
    if (result != SULFUR_STATUS_SUCCESS) x3d_internal_release_voices(runtime);
    return result;
}

static uint64_t resumed_clip_frame(const struct x3d_audio_clip *clip,const struct x3d_runtime_clip *playback,
    uint32_t rate,uint64_t length,double elapsed)
{
    const double pitch = clip->kind == AUDIO_BUFFER ? playback->pitch * exp2(playback->detune / 1200.) : playback->pitch;
    const long double advanced = (long double)elapsed * rate * fabs(pitch);
    if (!isfinite(advanced) || advanced < 0 || length == 0) return 0;
    uint64_t first = clip->loop_first < length ? clip->loop_first : 0;
    uint64_t end = clip->loop_end > first && clip->loop_end <= length ? clip->loop_end : length;
    if (pitch < 0) {
        const uint64_t reversed = length - end;
        end = length - first;
        first = reversed;
    }
    const long double position = playback->loop && advanced >= end ?
        first + fmodl(advanced - end,end - first) : fminl(advanced,length);
    return pitch < 0 && position < length ? length - 1 - (uint64_t)position : (uint64_t)position;
}

static sulfur_status step_audio_input(sulfur_x3d_runtime *runtime,struct x3d_runtime_voice *voice,double time,uint64_t frame)
{
    sulfur_time_sensor_state state;
    sulfur_status status = sulfur_time_sensor_get(runtime->instance,voice->sensor,&state);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (state.active && !voice->active) {
        const struct x3d_audio_clip *clip = runtime_audio_clip(runtime,voice->clip);
        const struct x3d_runtime_clip *playback = &runtime->clips[voice->clip];
        const bool resume = runtime->root->audio->resuming && state.elapsed > 0 && clip->kind <= AUDIO_BUFFER;
        if (voice->decoder != NULL) {
            const uint32_t rate = voice->decoded_format.sample_rate;
            const long double duration = (long double)clip->duration * rate;
            const uint64_t length = duration > 0 && duration < 0x1p64L ? (uint64_t)duration : 0;
            const uint64_t offset = resume ? resumed_clip_frame(clip,playback,rate,length,state.elapsed) : 0;
            status = restart_streamed_voice(voice,offset);
        } else if (resume && clip->resource != NULL) {
            sulfur_audio_buffer_view source;
            status = sulfur_audio_resource_get_view(clip->resource,&source);
            if (status == SULFUR_STATUS_SUCCESS) {
                const uint64_t offset = resumed_clip_frame(clip,playback,source.format.sample_rate,source.frames,state.elapsed);
                status = sulfur_audio_sound_seek(voice->sound,offset);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_sound_start(voice->sound,frame);
    } else if (!state.active && voice->active) {
        status = sulfur_audio_sound_stop(voice->sound,frame);
    }
    const bool paused = state.active && state.paused;
    if (status == SULFUR_STATUS_SUCCESS && paused != voice->paused)
        status = paused ? sulfur_audio_sound_pause(voice->sound,frame) : sulfur_audio_sound_resume(voice->sound,frame);
    if (status == SULFUR_STATUS_SUCCESS) {
        voice->active = state.active;
        voice->paused = paused;
        if (voice->decoder != NULL) status = feed_voice(voice,runtime->clips[voice->clip].loop);
    }
    if (status == SULFUR_STATUS_SUCCESS && !voice->stream_channels_announced &&
        runtime->model->audio_clips[voice->clip].kind == AUDIO_STREAM) {
        const uint32_t definition = runtime->model->audio_clips[voice->clip].definition+runtime->mapping.definition;
        sulfur_audio_format format;
        status = sulfur_audio_sound_get_format(voice->sound,&format);
        for (uint32_t i = 0; i < runtime->model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (runtime->model->route_nodes[i].definition != definition) continue;
            status = x3d_internal_emit_route_field(runtime,i,"channelCount",time,
                &(const struct x3d_event_value){.count = 1,.scalar = {format.channel_count}});
            break;
        }
        if (status == SULFUR_STATUS_SUCCESS) voice->stream_channels_announced = true;
    }
    return status;
}

static sulfur_status step_audio_processor(sulfur_x3d_runtime *runtime,const struct x3d_runtime_graph *graph,
    struct x3d_graph_node *entry,double time,uint64_t frame)
{
    const struct x3d_sound *sound = &runtime->sounds[entry->group];
    const struct x3d_audio_processor *processor = &sound->processor;
    const bool timed = !sound->stream_destination && x3d_internal_audio_processor_timed(processor->kind);
    bool active = sound->enabled;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (timed) {
        uint32_t sensor;
        sulfur_time_sensor_state state;
        status = sulfur_time_sensor_find(runtime->instance,entry->occurrence,&sensor);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_time_sensor_get(runtime->instance,sensor,&state);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        active = active && state.active && !state.paused;
    }
    if ((!entry->controls_set || active != entry->processing) &&
        (timed && processor->kind != SULFUR_AUDIO_NODE_GAIN)) {
        status = sulfur_audio_node_set_bypass(entry->node,!active);
    }
    float gain = active ? processor->gain : sound->stream_destination ? 0.f : 1.f;
    if (processor->kind == SULFUR_AUDIO_NODE_CHANNEL_SELECTOR &&
        processor->selected_channel >= graph->channel_capacity) gain = 0;
    if (status == SULFUR_STATUS_SUCCESS && entry->gain != NULL && (!entry->controls_set || gain != entry->applied_gain)) {
        status = entry->controls_set ? sulfur_audio_node_set_param_at(entry->gain,SULFUR_AUDIO_PARAM_GAIN,gain,frame) :
            sulfur_audio_node_set_param(entry->gain,SULFUR_AUDIO_PARAM_GAIN,gain);
    }
    if (status == SULFUR_STATUS_SUCCESS && processor->kind == SULFUR_AUDIO_NODE_COMPRESSOR) {
        float reduction;
        status = sulfur_audio_node_compressor_reduction(entry->node,&reduction);
        if (status == SULFUR_STATUS_SUCCESS && (!entry->controls_set || reduction != entry->reduction)) {
            for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
                if (runtime->model->route_nodes[i].definition == entry->definition) {
                    status = x3d_internal_emit_route_field(runtime,i,"reduction",time,
                        &(const struct x3d_event_value){.count = 1,.scalar = {reduction}});
                    break;
                }
            }
            entry->reduction = reduction;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && !entry->controls_set) {
        for (uint32_t i = 0; i < runtime->model->node_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (runtime->model->route_nodes[i].definition != entry->definition) continue;
            status = x3d_internal_emit_route_field(runtime,i,"channelCount",time,
                &(const struct x3d_event_value){.count = 1,.scalar = {entry->channels}});
            if (status == SULFUR_STATUS_SUCCESS && processor->kind == SULFUR_AUDIO_NODE_GAIN)
                status = x3d_internal_emit_route_field(runtime,i,"tailTime",time,
                    &(const struct x3d_event_value){.count = 1,.scalar = {0}});
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        entry->controls_set = true;
        entry->processing = active;
        entry->applied_gain = gain;
    }
    return status;
}

static sulfur_status update_voices(sulfur_x3d_runtime *runtime,double time,const sulfur_audio_listener *listener)
{
    if (runtime->voices != NULL && (!runtime->voices_prepared ||
        runtime->voice_revision != sulfur_scene_instance_structure_revision(runtime->instance))) x3d_internal_release_voices(runtime);
    sulfur_status status = runtime->voices_prepared && !runtime->priority_saturated ? SULFUR_STATUS_SUCCESS :
        prepare_voices(runtime,listener);
    const uint64_t frame = audio_frame(runtime->root->audio,time);
    for (uint32_t i = 0; i < runtime->voice_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct x3d_runtime_voice *voice = &runtime->voices[i];
        if (voice->processing == NULL) {
            status = step_audio_input(runtime,voice,time,frame);
        } else {
            struct x3d_runtime_graph *graph = voice->processing;
            for (uint32_t j = 0; j < graph->count && status == SULFUR_STATUS_SUCCESS; ++j) {
                struct x3d_graph_node *entry = &graph->nodes[j];
                if (entry->source != NULL && entry->source->sound != NULL)
                    status = step_audio_input(runtime,entry->source,time,frame);
                else if (entry->group != UINT32_MAX) status = step_audio_processor(runtime,graph,entry,time,frame);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && voice->element != NULL) {
            const sulfur_scene_audio_emitter emitter = sound_emitter(runtime,voice);
            struct x3d_runtime_audio *audio = runtime->root->audio;
            for (size_t output = 0; output < audio->output_count && status == SULFUR_STATUS_SUCCESS; ++output) {
                struct x3d_audio_output *target = &audio->outputs[output];
                const bool doppler = emitter.spatialize && (target->doppler ||
                    (voice->source != UINT32_MAX && runtime->sounds[voice->source].doppler));
                if (doppler) {
                    sulfur_audio_motion motion;
                    bool enabled;
                    status = sulfur_audio_renderer_get_motion(target->renderer,&motion,&enabled);
                    if (status == SULFUR_STATUS_SUCCESS && !enabled) {
                        motion = sulfur_audio_motion_default();
                        double units = 1;
                        (void)sulfur_scene_instance_get_axes(runtime->instance,NULL,&units);
                        motion.speed_of_sound /= units;
                        status = sulfur_audio_renderer_enable_motion(target->renderer,&motion);
                        target->motion_owned = status == SULFUR_STATUS_SUCCESS;
                    }
                }
                if (status == SULFUR_STATUS_SUCCESS)
                    status = sulfur_audio_renderer_set_element_motion(target->renderer,voice->element,doppler);
                if (status == SULFUR_STATUS_SUCCESS)
                    status = sulfur_scene_audio_set_emitter(target->bridge,voice->element,&emitter);
            }
        }
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = update_voices(mounted,time,listener);
    }
    return status;
}

static sulfur_status authored_audio_listener(sulfur_x3d_runtime *runtime,const sulfur_x3d_node_ref *target,
    sulfur_scene_camera_pose *pose,const struct x3d_runtime_clip **found)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(runtime->instance);
    for (uint32_t i = 0; i < runtime->model->audio_clip_count; ++i) {
        const struct x3d_audio_clip *clip = &runtime->model->audio_clips[i];
        if (clip->kind != AUDIO_LISTENER) continue;
        const uint32_t definition = clip->definition + runtime->mapping.definition;
        const struct x3d_runtime_audio *audio = runtime->root->audio;
        if (target != NULL || audio->output_count > 1) {
            bool selected = false;
            for (uint32_t j = 0; j < runtime->model->node_count && !selected; ++j) {
                const struct x3d_route_node *node = &runtime->model->route_nodes[j];
                if (node->definition != definition) continue;
                const uint32_t scope = node->scope+runtime->scope_base;
                if (target != NULL) {
                    selected = scope == target->scope && node->source == target->source_node;
                } else for (size_t k = 1; k < audio->output_count && !selected; ++k) {
                    const sulfur_x3d_node_ref other = audio->outputs[k].node;
                    selected = scope == other.scope && node->source == other.source_node;
                }
            }
            if (selected != (target != NULL)) continue;
        }
        for (uint32_t occurrence = sulfur_scene_next_occurrence(asset,definition,UINT32_MAX); occurrence != UINT32_MAX;
             occurrence = sulfur_scene_next_occurrence(asset,definition,occurrence)) {
            uint32_t sensor;
            bool visible;
            sulfur_time_sensor_state state;
            if (sulfur_time_sensor_find(runtime->instance,occurrence,&sensor) != SULFUR_STATUS_SUCCESS ||
                sulfur_time_sensor_get(runtime->instance,sensor,&state) != SULFUR_STATUS_SUCCESS ||
                sulfur_scene_instance_get_visible(runtime->instance,occurrence,&visible) != SULFUR_STATUS_SUCCESS ||
                !visible || !state.active || state.paused) continue;
            const struct x3d_runtime_clip *listener = &runtime->clips[i];
            *found = listener;
            if (listener->track_view) return SULFUR_STATUS_SUCCESS;
            sulfur_mat4d world;
            sulfur_quatd orientation;
            sulfur_status status = sulfur_scene_instance_get_world_f64(runtime->instance,occurrence,&world,NULL);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_transform_point_f64(world,listener->position,&pose->origin);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_scene_instance_get_world_rotation(runtime->instance,occurrence,&orientation);
            if (status == SULFUR_STATUS_SUCCESS)
                pose->orientation = sulfur_quatd_multiply(orientation,listener->orientation);
            return status;
        }
    }
    for (uint32_t i = 0; i < runtime->inline_count && !*found; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) {
            const sulfur_status status = authored_audio_listener(mounted,target,pose,found);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status bind_acoustic_appearance(sulfur_x3d_runtime *runtime,sulfur_scene_acoustic_geometry **geometry)
{
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        const struct x3d_runtime_node *state = &runtime->nodes[i];
        if (node->kind != ROUTE_ACOUSTIC || node->target_count == 0 || !x3d_internal_active_scope(runtime,node->scope)) continue;
        const bool enabled = state->acoustic_edited ? state->acoustic_enabled : node->binding->acoustic_enabled;
        if (!enabled) continue;
        sulfur_audio_acoustic_material material;
        const float *coefficients = state->acoustic_edited ? state->acoustic_coefficients : node->binding->acoustic_coefficients;
        sulfur_status status = sulfur_audio_acoustic_material_from_coefficients(coefficients[0],coefficients[1],
            coefficients[2],coefficients[3],&material);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (*geometry == NULL) {
            sulfur_audio_acoustic_material transparent = {0};
            for (uint32_t band = 0; band < SULFUR_AUDIO_ACOUSTIC_BANDS; ++band)
                transparent.absorption[band] = transparent.transmission[band] = 1.f;
            status = sulfur_scene_acoustic_geometry_create(runtime->instance,&transparent,geometry);
        }
        for (uint32_t j = 0; j < node->target_count && status == SULFUR_STATUS_SUCCESS; ++j)
            status = sulfur_scene_acoustic_geometry_set_definition_material(*geometry,node->targets[j],&material);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) {
            const sulfur_status status = bind_acoustic_appearance(mounted,geometry);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status acoustic_room_reverb(const sulfur_scene_instance *instance,
    const sulfur_scene_acoustic_geometry *geometry,sulfur_audio_reverb_description *reverb)
{
    *reverb = (sulfur_audio_reverb_description){0};
    if (geometry == NULL) return SULFUR_STATUS_SUCCESS;
    const size_t capacity = (size_t)sulfur_scene_instance_get_asset(instance)->material_count+1;
    sulfur_audio_acoustic_surface *surfaces = calloc(capacity,sizeof(*surfaces));
    if (surfaces == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_scene_acoustic_room room;
    sulfur_status status = sulfur_scene_acoustic_geometry_room(geometry,surfaces,capacity,&room);
    if (status == SULFUR_STATUS_SUCCESS && room.volume > 0 && room.area > 0) {
        double reflected = 0;
        for (size_t i = 0; i < room.surface_count; ++i) {
            for (uint32_t band = 0; band < SULFUR_AUDIO_ACOUSTIC_BANDS; ++band)
                reflected += surfaces[i].area*(1.0-surfaces[i].material.absorption[band]);
        }
        if (reflected > 0) {
            double decay[SULFUR_AUDIO_ACOUSTIC_BANDS];
            status = sulfur_audio_acoustic_reverberation_time(surfaces,room.surface_count,room.volume,
                SULFUR_AUDIO_REVERBERATION_EYRING,decay);
            if (status == SULFUR_STATUS_SUCCESS) {
                for (uint32_t band = 0; band < SULFUR_AUDIO_ACOUSTIC_BANDS; ++band)
                    if (decay[band] <= 0.0) decay[band] = 0.001;
                status = sulfur_audio_reverb_description_from_room(decay,room.volume,reverb);
            }
            if (status == SULFUR_STATUS_SUCCESS)
                reverb->wet *= (float)sqrt(fmin(1.0,reflected/(room.area*SULFUR_AUDIO_ACOUSTIC_BANDS)));
        }
    }
    free(surfaces);
    return status;
}

sulfur_status x3d_internal_update_audio(sulfur_x3d_runtime *runtime)
{
    sulfur_scene_camera_pose pose;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    struct x3d_runtime_audio *audio = runtime->audio;
    const uint64_t revision = sulfur_scene_instance_structure_revision(runtime->instance);
    if (!audio->acoustics_prepared || revision != audio->acoustic_revision) {
        sulfur_scene_acoustic_geometry *geometry = NULL;
        status = bind_acoustic_appearance(runtime,&geometry);
        sulfur_audio_reverb_description reverb;
        if (status == SULFUR_STATUS_SUCCESS) status = acoustic_room_reverb(runtime->instance,geometry,&reverb);
        for (size_t i = 0; i < audio->output_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            struct x3d_audio_output *output = &audio->outputs[i];
            if (reverb.wet > 0.f || output->reverb_owned) {
                status = sulfur_audio_renderer_set_reverb(output->renderer,reverb.wet > 0.f ? &reverb : NULL);
                if (status == SULFUR_STATUS_SUCCESS) output->reverb_owned = reverb.wet > 0.f;
            }
        }
        for (size_t i = 0; i < audio->output_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_scene_audio_set_acoustics(audio->outputs[i].bridge,geometry,NULL);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_scene_audio_set_reflections(audio->outputs[i].bridge,geometry != NULL);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_scene_acoustic_geometry_destroy(audio->acoustics);
            audio->acoustics = geometry;
            audio->acoustics_prepared = true;
            audio->acoustic_revision = revision;
        } else sulfur_scene_acoustic_geometry_destroy(geometry);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_evaluated_sensor_camera(runtime,runtime->time,runtime->aspect,&pose);
    sulfur_audio_listener listeners[X3D_AUDIO_LISTENER_LIMIT];
    for (size_t i = 0; i < audio->output_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct x3d_audio_output *output = &audio->outputs[i];
        const struct x3d_runtime_clip *authored = NULL;
        sulfur_scene_camera_pose listener_pose = pose;
        status = authored_audio_listener(runtime,i == 0 ? NULL : &output->node,&listener_pose,&authored);
        output->doppler = authored != NULL && authored->doppler;
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_renderer_set_output_gain(output->renderer,authored != NULL ? authored->gain : i == 0 ? 1.f : 0.f);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_scene_audio_listener(output->bridge,&listener_pose,&listeners[i]);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = update_voices(runtime,runtime->time,&listeners[0]);
    for (size_t i = 0; i < audio->output_count && status == SULFUR_STATUS_SUCCESS; ++i)
        status = sulfur_scene_audio_update(audio->outputs[i].bridge,&listeners[i]);
    return status;
}

static void release_voice_tree(sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL) return;
    x3d_internal_release_voices(runtime);
    for (uint32_t i = 0; i < runtime->inline_count; ++i) {
        const struct x3d_runtime_inline *state = runtime->nodes[runtime->inline_nodes[i]].inline_state;
        release_voice_tree(state->mounted);
        release_voice_tree(state->retiring);
    }
}

sulfur_status x3d_internal_runtime_disable_audio(sulfur_x3d_runtime *runtime)
{
    if (runtime == NULL || runtime->root != runtime) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (runtime->stepping) return SULFUR_STATUS_RESOURCE_BUSY;
    if (runtime->audio != NULL) {
        release_voice_tree(runtime);
        x3d_internal_release_audio_output(runtime);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_x3d_runtime_enable_audio(sulfur_x3d_runtime *runtime,const sulfur_x3d_audio_configuration *config)
{
    if (runtime == NULL || runtime->root != runtime || runtime->audio != NULL || runtime->stepping || config == NULL ||
        config->renderer == NULL || config->sample_rate == 0 || !isfinite(config->time_origin))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    struct x3d_runtime_audio *audio = calloc(1,sizeof(*audio));
    if (audio == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    audio->config = *config;
    if (audio->config.max_sounds == 0) audio->config.max_sounds = X3D_AUDIO_SOUND_LIMIT;
    size_t capacity, occupied;
    sulfur_audio_renderer_element_capacity(config->renderer,&capacity);
    sulfur_audio_renderer_element_count(config->renderer,&occupied);
    audio->voice_capacity = capacity-occupied < audio->config.max_sounds ? capacity-occupied : audio->config.max_sounds;
    sulfur_status status = sulfur_scene_audio_create(runtime->instance,config->renderer,audio->config.max_sounds,
        &audio->bridge);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(audio);
        return status;
    }
    audio->outputs[0] = (struct x3d_audio_output){.bridge = audio->bridge,.renderer = config->renderer};
    audio->output_count = 1;
    runtime->audio = audio;
    if (runtime->initialized) {
        audio->resuming = true;
        status = x3d_internal_update_audio(runtime);
        audio->resuming = false;
        if (status != SULFUR_STATUS_SUCCESS) (void)x3d_internal_runtime_disable_audio(runtime);
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_add_audio_listener(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref listener,
    sulfur_audio_renderer *renderer)
{
    if (runtime == NULL || runtime != runtime->root || runtime->audio == NULL || runtime->initialized ||
        runtime->stepping || renderer == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct x3d_runtime_audio *audio = runtime->audio;
    sulfur_x3d_runtime *scope = x3d_internal_runtime_in_scope(runtime,listener.scope);
    bool found = false;
    for (uint32_t i = 0; scope != NULL && i < scope->model->node_count && !found; ++i) {
        const struct x3d_route_node *node = &scope->model->route_nodes[i];
        found = node->scope+scope->scope_base == listener.scope && node->source == listener.source_node &&
            node->node_type != NULL && strcmp(node->node_type,"ListenerPointSource") == 0;
    }
    if (!found) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (audio->output_count == X3D_AUDIO_LISTENER_LIMIT) return SULFUR_STATUS_RESOURCE_BUSY;
    for (size_t i = 1; i < audio->output_count; ++i) {
        const sulfur_x3d_node_ref other = audio->outputs[i].node;
        if (other.scope == listener.scope && other.source_node == listener.source_node)
            return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t capacity, occupied;
    sulfur_audio_renderer_element_capacity(renderer,&capacity);
    sulfur_audio_renderer_element_count(renderer,&occupied);
    if (occupied != 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct x3d_audio_output output = {.node = listener,.renderer = renderer};
    sulfur_status status = sulfur_scene_audio_create(runtime->instance,renderer,audio->config.max_sounds,&output.bridge);
    sulfur_audio_renderer_group *group = audio->renderers;
    if (status == SULFUR_STATUS_SUCCESS && group == NULL) {
        size_t primary_elements;
        sulfur_audio_renderer_element_count(audio->config.renderer,&primary_elements);
        if (primary_elements != 0) status = SULFUR_STATUS_INVALID_ARGUMENT;
        else status = sulfur_audio_renderer_group_create(X3D_AUDIO_LISTENER_LIMIT,audio->config.max_sounds,&group);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_renderer_group_add(group,audio->config.renderer);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_renderer_group_add(group,renderer);
    if (status == SULFUR_STATUS_SUCCESS) {
        audio->renderers = group;
        audio->outputs[audio->output_count++] = output;
        if (audio->voice_capacity > capacity) audio->voice_capacity = capacity;
    } else {
        sulfur_scene_audio_destroy(output.bridge);
        if (audio->renderers == NULL) sulfur_audio_renderer_group_destroy(group);
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_render_audio(sulfur_x3d_runtime *runtime,uint64_t frame,
    const sulfur_audio_buffer_view *destinations,size_t count)
{
    if (runtime == NULL || runtime != runtime->root || runtime->audio == NULL || runtime->stepping ||
        destinations == NULL || count != runtime->audio->output_count) return SULFUR_STATUS_INVALID_ARGUMENT;
    const struct x3d_runtime_audio *audio = runtime->audio;
    return audio->renderers == NULL ? sulfur_audio_renderer_render(audio->config.renderer,frame,destinations) :
        sulfur_audio_renderer_group_render(audio->renderers,frame,destinations);
}

static sulfur_status render_audio_streams(sulfur_x3d_runtime *runtime,size_t max_frames)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < runtime->voice_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        struct x3d_runtime_voice *voice = &runtime->voices[i];
        if (voice->stream_buffer == NULL) continue;
        size_t frames;
        status = sulfur_audio_stream_writable(voice->stream,&frames);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (frames > max_frames) frames = max_frames;
        sulfur_audio_buffer_view buffer;
        status = sulfur_audio_buffer_get_view(voice->stream_buffer,&buffer);
        while (status == SULFUR_STATUS_SUCCESS && frames != 0) {
            sulfur_audio_buffer_view block = buffer;
            if (block.frames > frames) block.frames = frames;
            status = sulfur_audio_graph_render(voice->graph,voice->stream_frame,&block);
            size_t written = 0;
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_stream_write(voice->stream,&block,&written);
            if (status == SULFUR_STATUS_SUCCESS && written != block.frames) status = SULFUR_STATUS_RESOURCE_BUSY;
            voice->stream_frame += written;
            frames -= written;
        }
    }
    for (uint32_t i = 0; i < runtime->inline_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_x3d_runtime *mounted = runtime->nodes[runtime->inline_nodes[i]].inline_state->mounted;
        if (mounted != NULL) status = render_audio_streams(mounted,max_frames);
    }
    return status;
}

sulfur_status sulfur_x3d_runtime_render_streams(sulfur_x3d_runtime *runtime,size_t max_frames)
{
    if (runtime == NULL || runtime != runtime->root || runtime->audio == NULL || runtime->stepping)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    return render_audio_streams(runtime,max_frames);
}

sulfur_status sulfur_x3d_runtime_analyser_data(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    bool frequency,float *samples,size_t count)
{
    runtime = x3d_internal_runtime_in_scope(runtime,target.scope);
    if (runtime == NULL || samples == NULL || count == 0 || runtime->root->stepping)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    const uint32_t scope = target.scope-runtime->scope_base;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        if (node->scope != scope || node->source != target.source_node || node->kind != ROUTE_AUDIO_PROCESSOR)
            continue;
        for (uint32_t j = 0; j < runtime->voice_count; ++j) {
            const struct x3d_runtime_graph *graph = runtime->voices[j].processing;
            if (graph == NULL) continue;
            for (uint32_t k = 0; k < graph->count; ++k) {
                const struct x3d_graph_node *entry = &graph->nodes[k];
                if (entry->definition != node->definition) continue;
                return frequency ? sulfur_audio_node_analyser_frequency_data(entry->node,samples,count) :
                    sulfur_audio_node_analyser_time_data(entry->node,samples,count);
            }
        }
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_x3d_runtime_set_convolver_impulse(sulfur_x3d_runtime *runtime,sulfur_x3d_node_ref target,
    const sulfur_audio_resource *impulse,bool normalize)
{
    runtime = x3d_internal_runtime_in_scope(runtime,target.scope);
    if (runtime == NULL || runtime->root->stepping) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < runtime->model->node_count; ++i) {
        const struct x3d_route_node *node = &runtime->model->route_nodes[i];
        if (node->scope != target.scope-runtime->scope_base || node->source != target.source_node ||
            strcmp(node->node_type,"Convolver") != 0) continue;
        uint32_t group = x3d_internal_runtime_sound(runtime,node->definition);
        if (group == UINT32_MAX) return SULFUR_STATUS_UNSUPPORTED;
        sulfur_audio_resource *copy = NULL;
        if (impulse != NULL) {
            sulfur_audio_buffer_view view;
            sulfur_audio_resource_get_view(impulse,&view);
            if ((view.format.channel_count != 1 && view.format.channel_count != 2 && view.format.channel_count != 4) ||
                (runtime->root->audio != NULL && view.format.sample_rate != runtime->root->audio->config.sample_rate))
                return SULFUR_STATUS_UNSUPPORTED;
            sulfur_status status = sulfur_audio_resource_retain(impulse,&copy);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        for (uint32_t j = 0; j < runtime->voice_count; ++j) {
            struct x3d_runtime_voice *voice = &runtime->voices[j];
            if (voice->processing == NULL) continue;
            for (uint32_t k = 0; k < voice->processing->count; ++k) {
                struct x3d_graph_node *entry = &voice->processing->nodes[k];
                if (entry->group != group) continue;
                sulfur_audio_graph_collect(voice->graph,NULL);
                sulfur_status status = sulfur_audio_node_set_convolver(entry->node,copy,normalize);
                if (status != SULFUR_STATUS_SUCCESS) {
                    sulfur_audio_resource_destroy(copy);
                    return status;
                }
            }
        }
        struct x3d_audio_processor *processor = &runtime->sounds[group].processor;
        sulfur_audio_resource_destroy(processor->impulse);
        processor->impulse = copy;
        processor->normalize = normalize;
        processor->impulse_replaced = true;
        return SULFUR_STATUS_SUCCESS;
    }
    return SULFUR_STATUS_UNSUPPORTED;
}
