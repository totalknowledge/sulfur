#define _GNU_SOURCE
#include "x3d_internal.h"

sulfur_status x3d_internal_resolve_acoustic_properties(struct conversion *conversion,const sulfur_x3d_node *node,
    struct x3d_binding *appearance)
{
    if (!x3d_internal_version_four(conversion)) {
        x3d_internal_unsupported(conversion,node,NULL,"AcousticProperties requires X3D 4.0");
        return SULFUR_STATUS_SUCCESS;
    }
    x3d_internal_inspect_fields(conversion,node,"absorption diffuse specular refraction enabled description");
    x3d_internal_inspect_children(conversion,node);
    const float absorption = x3d_internal_document_number(conversion,node,"absorption",0);
    const float diffuse = x3d_internal_document_number(conversion,node,"diffuse",0);
    const float refraction = x3d_internal_document_number(conversion,node,"refraction",0);
    const float specular = x3d_internal_document_number(conversion,node,"specular",0);
    struct x3d_binding *source = &conversion->model->bindings[node->id];
    source->acoustic_coefficients[0] = absorption;
    source->acoustic_coefficients[1] = diffuse;
    source->acoustic_coefficients[2] = refraction;
    source->acoustic_coefficients[3] = specular;
    appearance->acoustic_source = node->id;
    sulfur_audio_acoustic_material material;
    sulfur_status status = sulfur_audio_acoustic_material_from_coefficients(absorption,diffuse,refraction,specular,
        &material);
    if (status != SULFUR_STATUS_SUCCESS) {
        x3d_internal_conversion_warning(conversion,node,NULL, "Acoustic coefficients do not fit the Audio energy budget",
                SULFUR_X3D_DIAGNOSTIC_FIELD, false);
        return SULFUR_STATUS_SUCCESS;
    }
    source->acoustic_authored = true;
    source->acoustic_enabled = x3d_internal_document_boolean(conversion,node,"enabled");
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status mono_audio(const struct composition *composition, size_t used, sulfur_audio_decoder *decoder,
    const sulfur_audio_decoder_information *info, int16_t **samples, size_t *frames)
{
    sulfur_audio_format block_format = info->format;
    block_format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    block_format.layout = SULFUR_AUDIO_INTERLEAVED;
    sulfur_audio_buffer *block = NULL;
    sulfur_status status = sulfur_audio_buffer_create(&block_format,X3D_AUDIO_BLOCK_FRAMES,&block);
    sulfur_audio_buffer_view view;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_buffer_get_view(block,&view);
    const size_t limit = used < X3D_AUDIO_DECODED_BYTES ? (X3D_AUDIO_DECODED_BYTES - used) / sizeof(int16_t) : 0;
    size_t capacity = 0;
    *samples = NULL;
    *frames = 0;
    while (status == SULFUR_STATUS_SUCCESS) {
        size_t read = 0;
        status = sulfur_audio_decoder_read(decoder,&view,&read);
        if (status != SULFUR_STATUS_SUCCESS || read == 0) break;
        if (read > limit - *frames) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        if (*frames + read > capacity) {
            size_t grown = capacity == 0 ? X3D_AUDIO_BLOCK_FRAMES * 16 : capacity * 2;
            if (grown > limit) grown = limit;
            if (grown < *frames + read) grown = *frames + read;
            int16_t *larger = realloc(*samples,grown * sizeof(*larger));
            if (larger == NULL) {
                status = SULFUR_STATUS_ALLOCATION_FAILED;
                break;
            }
            *samples = larger;
            capacity = grown;
        }
        float *interleaved = view.planes[0];
        sulfur_audio_buffer_view part = view;
        part.frames = read;
        sulfur_audio_buffer_view_downmix_mono(&part,interleaved);
        for (size_t f = 0; f < read; ++f)
            (*samples)[*frames + f] = (int16_t)lrintf(fmaxf(-1.0f,fminf(1.0f,interleaved[f])) * 32767.0f);
        *frames += read;
        if (read < X3D_AUDIO_BLOCK_FRAMES) break;
        if (composition != NULL) status = x3d_internal_composition_status(composition);
    }
    sulfur_audio_buffer_destroy(block);
    if (status == SULFUR_STATUS_SUCCESS && *frames == 0) status = SULFUR_STATUS_INVALID_RANGE;
    if (status != SULFUR_STATUS_SUCCESS) {
        free(*samples);
        *samples = NULL;
    }
    return status;
}

sulfur_status x3d_internal_open_audio_decoder(const void *data, size_t size, sulfur_audio_decoder **decoder,
    sulfur_audio_decoder_information *info)
{
    sulfur_status status = sulfur_audio_decoder_load_memory(data, size, decoder);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_decoder_get_information(*decoder,info);
    return status;
}

static bool streams_audio(const sulfur_audio_decoder_information *info)
{
    return info->frame_count != SULFUR_AUDIO_UNKNOWN_FRAME_COUNT &&
        info->frame_count > (uint64_t)X3D_AUDIO_STREAM_SECONDS * info->format.sample_rate;
}

static sulfur_status keep_encoded_clip(size_t *used, const sulfur_asset_resource *resource,
    const sulfur_audio_decoder_information *info, struct x3d_audio_clip *clip)
{
    if (*used > X3D_AUDIO_DECODED_BYTES || resource->size > X3D_AUDIO_DECODED_BYTES - *used) return SULFUR_STATUS_INVALID_RANGE;
    clip->encoded = malloc(resource->size);
    if (clip->encoded == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    memcpy(clip->encoded,resource->data,resource->size);
    clip->encoded_size = resource->size;
    clip->duration = (double)info->frame_count / info->format.sample_rate;
    *used += resource->size;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_decode_audio_clip(const struct composition *composition, size_t *used, const sulfur_asset_resource *resource,
    struct x3d_audio_clip *clip)
{
    sulfur_audio_decoder *decoder = NULL;
    sulfur_audio_decoder_information info;
    sulfur_status status = x3d_internal_open_audio_decoder(resource->data,resource->size,&decoder,&info);
    if (status == SULFUR_STATUS_SUCCESS && clip->kind == AUDIO_BUFFER) {
        sulfur_audio_format format = info.format;
        format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
        format.layout = SULFUR_AUDIO_PLANAR;
        const size_t limit = X3D_AUDIO_DECODED_BYTES - *used;
        status = sulfur_audio_decoder_create_resource_limited(decoder,&format,limit,&clip->resource);
        sulfur_audio_decoder_destroy(decoder);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_audio_buffer_view view;
            size_t bytes;
            sulfur_audio_resource_get_view(clip->resource,&view);
            sulfur_audio_format_storage_size(&view.format,view.frames,&bytes);
            *used += bytes;
            clip->duration = (double)view.frames / view.format.sample_rate;
        }
        return status;
    }
    if (status == SULFUR_STATUS_SUCCESS && streams_audio(&info)) {
        sulfur_audio_decoder_destroy(decoder);
        return keep_encoded_clip(used,resource,&info,clip);
    }
    int16_t *samples = NULL;
    size_t frames = 0;
    if (status == SULFUR_STATUS_SUCCESS) status = mono_audio(composition,*used,decoder,&info,&samples,&frames);
    sulfur_audio_decoder_destroy(decoder);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_S16,.layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = info.format.sample_rate,.channel_count = 1,.channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},
        .planes = {samples},.frames = frames};
    status = sulfur_audio_resource_create(&view,&clip->resource);
    free(samples);
    if (status == SULFUR_STATUS_SUCCESS) {
        *used += frames * sizeof(int16_t);
        clip->duration = (double)frames / info.format.sample_rate;
    }
    return status;
}

bool x3d_internal_audio_clip_loaded(const struct x3d_audio_clip *clip)
{
    return clip->resource != NULL || clip->encoded != NULL;
}

static void resolve_audio_clip(struct conversion *conversion, const sulfur_x3d_node *node,
    struct x3d_audio_clip *clip)
{
    clip->duration = -1;
    const sulfur_x3d_field *url = sulfur_x3d_find_field(conversion->document,node->id,"url");
    if (url == NULL || url->count == 0 || !x3d_internal_document_boolean(conversion,node,"load")) return;
    sulfur_x3d_document_diagnostic attempts[8];
    size_t attempt_count = 0, omitted = 0;
    for (size_t i = 0; i < url->count && !x3d_internal_audio_clip_loaded(clip); ++i) {
        sulfur_asset_location location = {0};
        sulfur_asset_resource source = {0};
        sulfur_status status = x3d_internal_composition_resource(conversion,node,i,X3D_AUDIO_SOURCE_BYTES,&source,&location);
        if (status == SULFUR_STATUS_SUCCESS && source.size == 0) status = SULFUR_STATUS_TRANSFER_FAILED;
        const bool retrieval = status != SULFUR_STATUS_SUCCESS;
        if (status == SULFUR_STATUS_SUCCESS) status = x3d_internal_decode_audio_clip(conversion->composition,&conversion->model->audio_bytes,&source,clip);
        sulfur_x3d_document_diagnostic attempt = {0};
        if (status != SULFUR_STATUS_SUCCESS) x3d_internal_resource_diagnostic_url(&attempt,&location,url->value.strings[i]);
        sulfur_asset_resource_release(&source);
        if (status == SULFUR_STATUS_SUCCESS) break;
        if (status == SULFUR_STATUS_ALLOCATION_FAILED || x3d_internal_composition_status(conversion->composition) != SULFUR_STATUS_SUCCESS) break;
        if (attempt_count == sizeof(attempts)/sizeof(*attempts)) {
            ++omitted;
            continue;
        }
        char effective_url[sizeof(attempt.effective_url)];
        memcpy(effective_url,attempt.effective_url,sizeof(effective_url));
        const char *reason = location.failure_reason[0] != '\0' ? location.failure_reason :
            status == SULFUR_STATUS_UNSUPPORTED ? "No audio codec recognizes the data" : sulfur_status_string(status);
        x3d_internal_conversion_diagnostic(&attempt,status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
            retrieval ? SULFUR_X3D_DIAGNOSTIC_IO : SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING,node,"url",reason);
        snprintf(attempt.effective_url,sizeof(attempt.effective_url),"%s",effective_url);
        const char *source_name = x3d_document_url_source(conversion->document,node->id,"url",&attempt);
        if (source_name != NULL) snprintf(attempt.source,sizeof(attempt.source),"%s",source_name);
        attempts[attempt_count++] = attempt;
    }
    sulfur_x3d_scene_information *info = &conversion->model->info;
    for (size_t i = 0; i < attempt_count; ++i) {
        attempts[i].recovered = x3d_internal_audio_clip_loaded(clip);
        x3d_internal_record_diagnostic(conversion->model,&attempts[i]);
    }
    info->dropped_diagnostic_count += omitted;
}

bool x3d_internal_audio_source_node(const char *type)
{
    return x3d_internal_token_in("AudioClip MovieTexture BufferAudioSource OscillatorSource MicrophoneSource ListenerPointSource StreamAudioSource",type);
}

void x3d_internal_destroy_stream_identifiers(struct x3d_stream_identifiers *identifiers)
{
    for (size_t i = 0; i < identifiers->count; ++i) free(identifiers->values[i]);
    free(identifiers->values);
}

static sulfur_status read_stream_identifiers(struct conversion *conversion,const sulfur_x3d_node *node,
    struct x3d_stream_identifiers *identifiers)
{
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document,node->id,"streamIdentifier");
    if (field == NULL || field->count == 0) return SULFUR_STATUS_SUCCESS;
    identifiers->values = calloc(field->count,sizeof(*identifiers->values));
    if (identifiers->values == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (size_t i = 0; i < field->count; ++i) {
        identifiers->values[i] = strdup(field->value.strings[i]);
        if (identifiers->values[i] == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        ++identifiers->count;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_audio_node_kind x3d_internal_audio_processor_kind(const char *type)
{
    if (strcmp(type,"ChannelMerger") == 0) return SULFUR_AUDIO_NODE_CHANNEL_MERGER;
    if (strcmp(type,"ChannelSplitter") == 0) return SULFUR_AUDIO_NODE_CHANNEL_SPLITTER;
    if (strcmp(type,"ChannelSelector") == 0) return SULFUR_AUDIO_NODE_CHANNEL_SELECTOR;
    if (x3d_internal_token_in("Gain StreamAudioDestination",type)) return SULFUR_AUDIO_NODE_GAIN;
    if (strcmp(type,"Delay") == 0) return SULFUR_AUDIO_NODE_DELAY;
    if (strcmp(type,"BiquadFilter") == 0) return SULFUR_AUDIO_NODE_BIQUAD;
    if (strcmp(type,"Convolver") == 0) return SULFUR_AUDIO_NODE_CONVOLVER;
    if (strcmp(type,"DynamicsCompressor") == 0) return SULFUR_AUDIO_NODE_COMPRESSOR;
    if (strcmp(type,"WaveShaper") == 0) return SULFUR_AUDIO_NODE_WAVESHAPER;
    if (strcmp(type,"Analyser") == 0) return SULFUR_AUDIO_NODE_ANALYSER;
    return 0;
}

bool x3d_internal_audio_processor_timed(sulfur_audio_node_kind kind)
{
    return kind == SULFUR_AUDIO_NODE_GAIN || kind == SULFUR_AUDIO_NODE_DELAY || kind == SULFUR_AUDIO_NODE_BIQUAD ||
        kind == SULFUR_AUDIO_NODE_CONVOLVER || kind == SULFUR_AUDIO_NODE_COMPRESSOR ||
        kind == SULFUR_AUDIO_NODE_WAVESHAPER || kind == SULFUR_AUDIO_NODE_ANALYSER;
}

bool x3d_internal_audio_group_node(const char *type)
{
    return x3d_internal_token_in("Sound SpatialSound AudioDestination",type) || x3d_internal_audio_processor_kind(type) != 0;
}

static const char *audio_string(const struct conversion *conversion,const sulfur_x3d_node *node,
    const char *field,const char *fallback)
{
    const sulfur_x3d_field *value = sulfur_x3d_find_field(conversion->document,node->id,field);
    return value != NULL && value->count != 0 ? value->value.strings[0] : fallback;
}

static bool audio_flag(const struct conversion *conversion,const sulfur_x3d_node *node,const char *field)
{
    const sulfur_x3d_field *value = sulfur_x3d_find_field(conversion->document,node->id,field);
    return value != NULL && value->value.boolean;
}

sulfur_status x3d_internal_audio_pcm_resource(const double *samples,size_t count,int32_t channels,double rate,
    size_t *used,struct x3d_audio_clip *clip)
{
    const sulfur_audio_channel order[] = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT,SULFUR_AUDIO_CHANNEL_FRONT_RIGHT,
        SULFUR_AUDIO_CHANNEL_FRONT_CENTER,SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY,SULFUR_AUDIO_CHANNEL_SIDE_LEFT,
        SULFUR_AUDIO_CHANNEL_SIDE_RIGHT,SULFUR_AUDIO_CHANNEL_BACK_LEFT,SULFUR_AUDIO_CHANNEL_BACK_RIGHT};
    if (channels <= 0 || (size_t)channels > sizeof(order)/sizeof(*order) || !(rate >= 1 && rate <= UINT32_MAX) ||
        trunc(rate) != rate || count % (size_t)channels != 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count > (X3D_AUDIO_DECODED_BYTES - *used) / sizeof(float)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_audio_format format = {.layout = SULFUR_AUDIO_PLANAR,.sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .sample_rate = (uint32_t)rate,.channel_count = (uint32_t)channels};
    memcpy(format.channels,order,(size_t)channels*sizeof(order[0]));
    if (channels == 1) format.channels[0] = SULFUR_AUDIO_CHANNEL_FRONT_CENTER;
    const size_t frames = count / (size_t)channels;
    sulfur_audio_buffer *buffer = NULL;
    sulfur_status status = sulfur_audio_buffer_create(&format,frames,&buffer);
    sulfur_audio_buffer_view view;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_buffer_get_view(buffer,&view);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (int32_t channel = 0; channel < channels; ++channel) {
            float *output = view.planes[channel];
            for (size_t frame = 0; frame < frames; ++frame) {
                const double sample = samples[(size_t)channel * frames + frame];
                if (!isfinite(sample) || fabs(sample) > FLT_MAX) {
                    sulfur_audio_buffer_destroy(buffer);
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                output[frame] = (float)sample;
            }
        }
        status = sulfur_audio_resource_create(&view,&clip->resource);
    }
    sulfur_audio_buffer_destroy(buffer);
    if (status == SULFUR_STATUS_SUCCESS) {
        *used += count * sizeof(float);
        clip->duration = frames / rate;
    }
    return status;
}

void x3d_internal_audio_buffer_loop(const sulfur_x3d_document *document,const sulfur_x3d_node *node,
    struct x3d_audio_clip *clip)
{
    const sulfur_x3d_field *first_field = sulfur_x3d_find_field(document,node->id,"loopStart");
    const sulfur_x3d_field *end_field = sulfur_x3d_find_field(document,node->id,"loopEnd");
    const double first = first_field != NULL ? first_field->value.numbers[0] : 0;
    const double end = end_field != NULL ? end_field->value.numbers[0] : 0;
    sulfur_audio_buffer_view view;
    sulfur_audio_resource_get_view(clip->resource,&view);
    clip->loop_first = first >= clip->duration ? view.frames - 1 : (uint64_t)(first * view.format.sample_rate);
    clip->loop_end = end == 0 || end >= clip->duration ? view.frames : (uint64_t)(end * view.format.sample_rate);
    if (clip->loop_end <= clip->loop_first) clip->loop_end = view.frames;
}

static sulfur_status inline_audio_buffer(struct conversion *conversion,const sulfur_x3d_node *node,
    const sulfur_x3d_field *samples,struct x3d_audio_clip *clip)
{
    const sulfur_x3d_field *channels_field = sulfur_x3d_find_field(conversion->document,node->id,"numberOfChannels");
    const int32_t channels = channels_field != NULL ? channels_field->value.integers[0] : 0;
    const double rate = x3d_internal_document_number(conversion,node,"sampleRate",0);
    const sulfur_status status = x3d_internal_audio_pcm_resource(samples->value.numbers,samples->count,channels,rate,
        &conversion->model->audio_bytes,clip);
    return status == SULFUR_STATUS_INVALID_ARGUMENT ?
        x3d_internal_invalid_field(conversion,node,"buffer","Buffer requires finite samples and a valid planar PCM format") : status;
}

static sulfur_status audio_waveform(struct conversion *conversion,const sulfur_x3d_node *source,
    struct x3d_audio_clip *clip)
{
    const sulfur_x3d_node *node = x3d_internal_resolved_node(conversion,source,"periodicWave",true);
    if (node == NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_x3d_binding *binding = &conversion->model->bindings[node->id].published;
    if (binding->definition == UINT32_MAX) {
        sulfur_scene_node definition = sulfur_scene_node_default();
        definition.id = node->id;
        definition.name = node->def != NULL ? node->def : node->type;
        sulfur_status status = sulfur_scene_add_definition(conversion->model->scene,&definition,&binding->definition);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    clip->wave_definition = binding->definition;
    x3d_internal_inspect_fields(conversion,node,"description enabled optionsReal optionsImag type");
    x3d_internal_inspect_children(conversion,node);
    if (!x3d_internal_document_boolean(conversion,node,"enabled")) return SULFUR_STATUS_SUCCESS;
    const char *type = audio_string(conversion,node,"type","SQUARE");
    const char *const kinds[] = {"SINE","SQUARE","SAWTOOTH","TRIANGLE","CUSTOM"};
    for (size_t i = 0; i < sizeof(kinds)/sizeof(*kinds); ++i) {
        if (strcmp(type,kinds[i]) == 0) {
            clip->waveform = (sulfur_audio_oscillator_type)(SULFUR_AUDIO_OSCILLATOR_SINE + i);
            break;
        }
    }
    if (strcmp(type,"CUSTOM") != 0) {
        if (!x3d_internal_token_in("SINE SQUARE SAWTOOTH TRIANGLE",type))
            return x3d_internal_invalid_field(conversion,node,"type","Unknown periodic waveform");
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_x3d_field *real = sulfur_x3d_find_field(conversion->document,node->id,"optionsReal");
    const sulfur_x3d_field *imag = sulfur_x3d_find_field(conversion->document,node->id,"optionsImag");
    if (real == NULL || imag == NULL || real->count != imag->count || real->count < 2 || real->count > 4096) {
        return x3d_internal_invalid_field(conversion,node,"optionsReal","Custom waves need matching coefficient arrays with 2 to 4096 terms");
    }
    const size_t count = real->count;
    float *coefficients = malloc(2U * count * sizeof(*coefficients));
    if (coefficients == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (size_t i = 0; i < count; ++i) {
        coefficients[i] = (float)real->value.numbers[i];
        coefficients[count+i] = (float)imag->value.numbers[i];
    }
    const sulfur_status status = sulfur_audio_periodic_wave_create(coefficients,coefficients+count,count,true,&clip->wave);
    free(coefficients);
    return status;
}

sulfur_status x3d_internal_audio_clip_definition(struct conversion *conversion, const sulfur_x3d_node *source, uint32_t *clip)
{
    *clip = UINT32_MAX;
    const char *container = source->container_field == NULL ? "source" : source->container_field;
    if (!x3d_internal_token_in("source inputs children",container)) {
        x3d_internal_unsupported(conversion,source,"containerField","Unsupported audio source placement");
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_x3d_node *node = x3d_internal_resolved_node(conversion,source,container,true);
    if (node == NULL) return SULFUR_STATUS_SUCCESS;
    sulfur_x3d *model = conversion->model;
    for (uint32_t i = 0; i < model->audio_clip_count; ++i) {
        if (model->bindings[node->id].published.definition == model->audio_clips[i].definition) {
            *clip = i;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    const char *type = node->type;
    const enum x3d_audio_source_kind kind = strcmp(type,"BufferAudioSource") == 0 ? AUDIO_BUFFER :
        strcmp(type,"OscillatorSource") == 0 ? AUDIO_OSCILLATOR : strcmp(type,"MicrophoneSource") == 0 ? AUDIO_MICROPHONE :
        strcmp(type,"ListenerPointSource") == 0 ? AUDIO_LISTENER :
        strcmp(type,"StreamAudioSource") == 0 ? AUDIO_STREAM : AUDIO_CLIP;
    if (kind != AUDIO_CLIP && !x3d_internal_version_four(conversion)) {
        x3d_internal_unsupported(conversion,node,NULL,"This audio source requires X3D 4.0");
        return SULFUR_STATUS_SUCCESS;
    }
    x3d_internal_inspect_fields(conversion,node,kind == AUDIO_BUFFER ?
        "description buffer bufferDuration channelCountMode channelInterpretation url loop loopStart loopEnd numberOfChannels sampleRate playbackRate detune "
        "startTime stopTime pauseTime resumeTime load gain enabled" : kind == AUDIO_OSCILLATOR ?
        "description frequency detune startTime stopTime pauseTime resumeTime gain enabled" : kind == AUDIO_MICROPHONE ?
        "description mediaDeviceID startTime stopTime pauseTime resumeTime gain enabled" : kind == AUDIO_LISTENER ?
        "description position orientation trackCurrentView dopplerEnabled interauralDistance startTime stopTime pauseTime "
        "resumeTime gain enabled" : kind == AUDIO_STREAM ?
        "description streamIdentifier channelCountMode channelInterpretation startTime stopTime pauseTime resumeTime gain enabled" :
        "description url loop pitch speed startTime stopTime pauseTime resumeTime load gain enabled repeatS repeatT");
    if (kind != AUDIO_OSCILLATOR) x3d_internal_inspect_children(conversion,node);
    if (model->audio_clip_count == model->audio_clip_capacity) {
        const uint32_t capacity = model->audio_clip_capacity == 0 ? 4 : model->audio_clip_capacity * 2;
        struct x3d_audio_clip *clips = realloc(model->audio_clips,capacity * sizeof(*clips));
        if (clips == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        model->audio_clips = clips;
        model->audio_clip_capacity = capacity;
    }
    const char *speed_field = kind == AUDIO_BUFFER ? "playbackRate" : strcmp(type,"MovieTexture") == 0 ? "speed" : "pitch";
    struct x3d_audio_clip entry = {.kind = kind,.wave_definition = UINT32_MAX,.pitch = x3d_internal_document_number(conversion,node,speed_field,1.0f),
        .gain = kind == AUDIO_LISTENER ? 1.f : x3d_internal_document_number(conversion,node,"gain",1.0f),
        .frequency = x3d_internal_document_number(conversion,node,"frequency",440.f),.detune = x3d_internal_document_number(conversion,node,"detune",0.f),
        .waveform = SULFUR_AUDIO_OSCILLATOR_SINE,.orientation = sulfur_quatd_identity()};
    if (kind == AUDIO_LISTENER) {
        const sulfur_x3d_field *gain = sulfur_x3d_find_field(conversion->document,node->id,"gain");
        entry.gain = gain == NULL ? 1.f : (float)gain->value.integers[0];
    }
    entry.loop = kind >= AUDIO_OSCILLATOR || audio_flag(conversion,node,"loop");
    const double speed = entry.pitch * exp2((kind == AUDIO_BUFFER ? entry.detune : 0.f) / 1200.0);
    if (!(fabs(speed) <= SULFUR_AUDIO_MAX_PITCH && (kind == AUDIO_BUFFER || speed > 0))) {
        x3d_internal_conversion_warning(conversion,node,speed_field,
            "Playback speed is outside the Audio sound range",SULFUR_X3D_DIAGNOSTIC_FIELD, true);
        entry.pitch = 1.f;
        if (kind == AUDIO_BUFFER) entry.detune = 0.f;
    }
    if (!(isfinite(entry.gain) && entry.gain >= 0.f))
        return x3d_internal_invalid_field(conversion,node,"gain","Audio gain must be finite and nonnegative");
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (kind == AUDIO_BUFFER) {
        const char *mode = audio_string(conversion,node,"channelCountMode","MAX");
        if (!x3d_internal_token_in("EXPLICIT CLAMPED_MAX MAX",mode))
            return x3d_internal_invalid_field(conversion,node,"channelCountMode","Unknown audio channel count mode");
        const char *interpretation = audio_string(conversion,node,"channelInterpretation","SPEAKERS");
        if (!x3d_internal_token_in("SPEAKERS DISCRETE",interpretation))
            return x3d_internal_invalid_field(conversion,node,"channelInterpretation","Unknown audio channel interpretation");
        const sulfur_x3d_field *samples = sulfur_x3d_find_field(conversion->document,node->id,"buffer");
        if (samples != NULL && samples->count != 0) status = inline_audio_buffer(conversion,node,samples,&entry);
        else resolve_audio_clip(conversion,node,&entry);
        if (status == SULFUR_STATUS_SUCCESS && entry.resource != NULL) {
            const double first = x3d_internal_document_number(conversion,node,"loopStart",0);
            const double end = x3d_internal_document_number(conversion,node,"loopEnd",0);
            if (!(isfinite(first) && first >= 0 && isfinite(end) && end >= 0)) {
                status = x3d_internal_invalid_field(conversion,node,"loopStart","Loop times must be finite and nonnegative");
            } else x3d_internal_audio_buffer_loop(conversion->document,node,&entry);
        }
    } else if (kind == AUDIO_OSCILLATOR) {
        if (!(isfinite(entry.frequency) && entry.frequency >= 0.f) || !isfinite(entry.detune))
            return x3d_internal_invalid_field(conversion,node,"frequency","Oscillator frequency must be finite and nonnegative");
        bool wave_set = false;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child);
             child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
            if (x3d_internal_metadata_node(child)) continue;
            if (strcmp(child->type,"PeriodicWave") == 0 && !wave_set) {
                status = audio_waveform(conversion,child,&entry);
                wave_set = true;
            } else x3d_internal_unsupported(conversion,child,NULL,"Unsupported OscillatorSource child");
        }
    } else if (kind == AUDIO_MICROPHONE) {
        entry.device = strdup(audio_string(conversion,node,"mediaDeviceID",""));
        if (entry.device == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    } else if (kind == AUDIO_STREAM) {
        status = read_stream_identifiers(conversion,node,&entry.identifiers);
    } else if (kind == AUDIO_LISTENER) {
        const sulfur_vec3f position = x3d_internal_document_vector(conversion,node,"position",(sulfur_vec3f){0});
        entry.position = (sulfur_vec3d){position.x,position.y,position.z};
        entry.track_view = audio_flag(conversion,node,"trackCurrentView");
        const sulfur_x3d_field *orientation = sulfur_x3d_find_field(conversion->document,node->id,"orientation");
        if (orientation != NULL) {
            const double *values = orientation->value.numbers;
            if (values[3] != 0) status = sulfur_quatd_from_axis_angle((sulfur_vec3d){values[0],values[1],values[2]},
                values[3],&entry.orientation);
        }
        entry.doppler = audio_flag(conversion,node,"dopplerEnabled");
        if (x3d_internal_document_number(conversion,node,"interauralDistance",0) != 0)
            x3d_internal_unsupported(conversion,node,"interauralDistance","The host renderer supplies the binaural profile");
    } else resolve_audio_clip(conversion,node,&entry);

    const double playback_rate = entry.pitch * exp2((kind == AUDIO_BUFFER ? entry.detune : 0.f) / 1200.0);
    sulfur_time_sensor_inputs inputs = {.cycle_interval = entry.duration > 0 && playback_rate != 0 ?
        entry.duration / fabs(playback_rate) : 1,
        .enabled = x3d_internal_document_boolean(conversion,node,"enabled"),.loop = entry.loop || playback_rate == 0};
    const char *const names[] = {"startTime","stopTime","pauseTime","resumeTime"};
    double *values[] = {&inputs.start_time,&inputs.stop_time,&inputs.pause_time,&inputs.resume_time};
    for (unsigned i = 0; i < sizeof(names)/sizeof(names[0]); ++i) {
        const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document,node->id,names[i]);
        if (field != NULL) *values[i] = field->value.numbers[0];
    }
    sulfur_scene_node definition = sulfur_scene_node_default();
    definition.id = node->id;
    definition.name = node->def != NULL ? node->def : node->type;
    definition.time_sensor = &inputs;
    const sulfur_x3d_field *description = sulfur_x3d_find_field(conversion->document,node->id,"description");
    definition.time_sensor_description = description != NULL ? description->value.strings[0] : "";
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_add_definition(model->scene,&definition,&entry.definition);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_resource_destroy(entry.resource);
        sulfur_audio_periodic_wave_destroy(entry.wave);
        free(entry.device);
        free(entry.encoded);
        x3d_internal_destroy_stream_identifiers(&entry.identifiers);
        return status;
    }
    model->bindings[node->id].published.definition = entry.definition;
    *clip = model->audio_clip_count;
    model->audio_clips[model->audio_clip_count++] = entry;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_audio_channel_count_mode x3d_internal_audio_channel_count_mode(const char *name)
{
    if (strcmp(name,"MAX") == 0) return SULFUR_AUDIO_CHANNELS_MAX;
    if (strcmp(name,"CLAMPED_MAX") == 0) return SULFUR_AUDIO_CHANNELS_CLAMPED_MAX;
    if (strcmp(name,"EXPLICIT") == 0) return SULFUR_AUDIO_CHANNELS_EXPLICIT;
    return 0;
}

sulfur_audio_channel_interpretation x3d_internal_audio_channel_interpretation(const char *name)
{
    if (strcmp(name,"SPEAKERS") == 0) return SULFUR_AUDIO_INTERPRETATION_SPEAKERS;
    if (strcmp(name,"DISCRETE") == 0) return SULFUR_AUDIO_INTERPRETATION_DISCRETE;
    return 0;
}

sulfur_audio_biquad_type x3d_internal_audio_filter_type(const char *name)
{
    const char *const names[] = {"LOWPASS","HIGHPASS","BANDPASS","LOWSHELF","HIGHSHELF","PEAKING","NOTCH","ALLPASS"};
    for (size_t i = 0; i < sizeof(names)/sizeof(*names); ++i) {
        if (strcmp(name,names[i]) == 0) return (sulfur_audio_biquad_type)(SULFUR_AUDIO_BIQUAD_LOWPASS + i);
    }
    return 0;
}

const char *const x3d_internal_compressor_fields[] = {"threshold","knee","ratio","attack","release"};

const sulfur_audio_param x3d_internal_compressor_parameters[] = {
    SULFUR_AUDIO_PARAM_THRESHOLD,SULFUR_AUDIO_PARAM_KNEE,SULFUR_AUDIO_PARAM_RATIO,
    SULFUR_AUDIO_PARAM_ATTACK,SULFUR_AUDIO_PARAM_RELEASE,
};

static sulfur_status audio_processor_samples(struct conversion *conversion,const sulfur_x3d_node *node,
    struct x3d_audio_processor *processor)
{
    const bool curve = processor->kind == SULFUR_AUDIO_NODE_WAVESHAPER;
    const char *name = curve ? "curve" : "buffer";
    const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document,node->id,name);
    if (field == NULL || field->count == 0) return SULFUR_STATUS_SUCCESS;
    if ((curve && field->count < 2) || field->count > X3D_AUDIO_SOURCE_BYTES/sizeof(float) ||
        field->count > (X3D_AUDIO_DECODED_BYTES-conversion->model->audio_bytes)/sizeof(float))
        return x3d_internal_invalid_field(conversion,node,name,"Invalid Audio graph sample array size");
    for (size_t i = 0; i < field->count; ++i) {
        if (!isfinite(field->value.numbers[i]) || fabs(field->value.numbers[i]) > FLT_MAX)
            return x3d_internal_invalid_field(conversion,node,name,"Audio graph samples must be finite float values");
    }
    processor->samples = malloc(field->count*sizeof(float));
    if (processor->samples == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    for (size_t i = 0; i < field->count; ++i) processor->samples[i] = (float)field->value.numbers[i];
    processor->sample_count = field->count;
    conversion->model->audio_bytes += field->count*sizeof(float);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status audio_processor_fields(struct conversion *conversion,const sulfur_x3d_node *node,
    struct x3d_audio_processor *processor,sulfur_time_sensor_inputs *timer)
{
    processor->channels = (sulfur_audio_channel_configuration){
        .channel_count = 2,
        .mode = x3d_internal_audio_channel_count_mode(audio_string(conversion,node,"channelCountMode","MAX")),
        .interpretation = x3d_internal_audio_channel_interpretation(audio_string(conversion,node,"channelInterpretation","SPEAKERS")),
    };
    if (processor->channels.mode == 0)
        return x3d_internal_invalid_field(conversion,node,"channelCountMode","Unknown audio channel count mode");
    if (processor->channels.interpretation == 0)
        return x3d_internal_invalid_field(conversion,node,"channelInterpretation","Unknown audio channel interpretation");
    const bool stream = strcmp(node->type,"StreamAudioDestination") == 0;
    const bool timed = !stream && x3d_internal_audio_processor_timed(processor->kind);
    const char *const extra = stream ? "mediaDeviceID streamIdentifier" : processor->kind == SULFUR_AUDIO_NODE_CHANNEL_SELECTOR ? "channelSelection" :
        processor->kind == SULFUR_AUDIO_NODE_CHANNEL_SPLITTER ? "outputs" :
        processor->kind == SULFUR_AUDIO_NODE_DELAY ? "delayTime maxDelayTime" :
        processor->kind == SULFUR_AUDIO_NODE_BIQUAD ? "frequency detune qualityFactor type tailTime" :
        processor->kind == SULFUR_AUDIO_NODE_CONVOLVER ? "buffer normalize tailTime" :
        processor->kind == SULFUR_AUDIO_NODE_COMPRESSOR ? "threshold knee ratio attack release tailTime" :
        processor->kind == SULFUR_AUDIO_NODE_WAVESHAPER ? "curve oversample tailTime" :
        processor->kind == SULFUR_AUDIO_NODE_ANALYSER ? "fftSize minDecibels maxDecibels smoothingTimeConstant tailTime" :
        processor->kind == SULFUR_AUDIO_NODE_GAIN ? "tailTime" : "";
    char fields[228];
    snprintf(fields,sizeof(fields),"children description enabled gain channelInterpretation channelCountMode %s %s",
        timed ? "startTime stopTime pauseTime resumeTime" : "",extra);
    x3d_internal_inspect_fields(conversion,node,fields);
    processor->gain = x3d_internal_document_number(conversion,node,"gain",1.f);
    if (!isfinite(processor->gain)) return x3d_internal_invalid_field(conversion,node,"gain","Audio gain must be finite");
    if (processor->kind == SULFUR_AUDIO_NODE_CHANNEL_SELECTOR) {
        const sulfur_x3d_field *selection = sulfur_x3d_find_field(conversion->document,node->id,"channelSelection");
        if (selection != NULL && (selection->value.integers[0] < 0 ||
            selection->value.integers[0] >= SULFUR_AUDIO_MAX_CHANNELS))
            return x3d_internal_invalid_field(conversion,node,"channelSelection","Channel index is outside the Audio graph range");
        processor->selected_channel = selection != NULL ? (uint32_t)selection->value.integers[0] : 0;
    }
    if (processor->kind == SULFUR_AUDIO_NODE_DELAY) {
        const sulfur_x3d_field *maximum = sulfur_x3d_find_field(conversion->document,node->id,"maxDelayTime");
        const sulfur_x3d_field *delay = sulfur_x3d_find_field(conversion->document,node->id,"delayTime");
        processor->max_delay = maximum != NULL ? maximum->value.numbers[0] : 1;
        processor->delay = delay != NULL ? delay->value.numbers[0] : 0;
        if (!(processor->max_delay >= 0 && processor->max_delay <= 180))
            return x3d_internal_invalid_field(conversion,node,"maxDelayTime","Audio graph delay capacity must be between 0 and 180 seconds");
        if (!(processor->delay >= 0 && processor->delay <= processor->max_delay))
            return x3d_internal_invalid_field(conversion,node,"delayTime","Delay must be between zero and maxDelayTime");
    }
    if (processor->kind == SULFUR_AUDIO_NODE_BIQUAD) {
        processor->filter = x3d_internal_audio_filter_type(audio_string(conversion,node,"type","LOWPASS"));
        processor->gain = x3d_internal_document_number(conversion,node,"gain",1.f);
        processor->frequency = x3d_internal_document_number(conversion,node,"frequency",350.f);
        processor->detune = x3d_internal_document_number(conversion,node,"detune",0.f);
        processor->quality = x3d_internal_document_number(conversion,node,"qualityFactor",1.f);
        if (processor->filter == 0) return x3d_internal_invalid_field(conversion,node,"type","Unknown biquad filter type");
        if (!isfinite(processor->frequency) || processor->frequency < 0 || !isfinite(processor->detune) ||
            !isfinite(processor->quality) || processor->quality < 0)
            return x3d_internal_invalid_field(conversion,node,"frequency","Biquad frequency and quality must be finite and nonnegative");
    }
    if (processor->kind == SULFUR_AUDIO_NODE_ANALYSER) {
        const sulfur_x3d_field *fft = sulfur_x3d_find_field(conversion->document,node->id,"fftSize");
        processor->analyser = (sulfur_audio_analyser_configuration){.fft_size = fft == NULL ? 2048 : (uint32_t)fft->value.integers[0],
            .min_decibels = x3d_internal_document_number(conversion,node,"minDecibels",-100),
            .max_decibels = x3d_internal_document_number(conversion,node,"maxDecibels",-30),
            .smoothing = x3d_internal_document_number(conversion,node,"smoothingTimeConstant",0.8f)};
        if (!sulfur_audio_analyser_configuration_valid(&processor->analyser))
            return x3d_internal_invalid_field(conversion,node,"fftSize","Invalid analyser FFT size, decibel interval, or smoothing");
    }
    if (processor->kind == SULFUR_AUDIO_NODE_COMPRESSOR) {
        const float defaults[] = {-24,30,12,0.003f,0.25f};
        for (size_t i = 0; i < sizeof(defaults)/sizeof(*defaults); ++i) {
            processor->dynamics[i] = x3d_internal_document_number(conversion,node,x3d_internal_compressor_fields[i],defaults[i]);
            if (!isfinite(processor->dynamics[i]))
                return x3d_internal_invalid_field(conversion,node,x3d_internal_compressor_fields[i],"Compressor parameter must be finite");
        }
    }
    if (processor->kind == SULFUR_AUDIO_NODE_WAVESHAPER) {
        const char *oversample = audio_string(conversion,node,"oversample","NONE");
        if (!x3d_internal_token_in("NONE 2X 4X",oversample)) return x3d_internal_invalid_field(conversion,node,"oversample","Unknown oversampling mode");
        processor->oversample = strcmp(oversample,"2X") == 0 ? 2 : strcmp(oversample,"4X") == 0 ? 4 : 1;
    }
    if (processor->kind == SULFUR_AUDIO_NODE_CONVOLVER) {
        const sulfur_x3d_field *normalize = sulfur_x3d_find_field(conversion->document,node->id,"normalize");
        processor->normalize = normalize != NULL && normalize->value.boolean;
    }
    if (x3d_internal_document_number(conversion,node,"tailTime",0) != 0)
        x3d_internal_unsupported(conversion,node,"tailTime","The Audio graph uses the native processing tail");
    if (timed) {
        *timer = (sulfur_time_sensor_inputs){.cycle_interval = 1,.enabled = x3d_internal_document_boolean(conversion,node,"enabled"),.loop = true};
        const char *const names[] = {"startTime","stopTime","pauseTime","resumeTime"};
        double *values[] = {&timer->start_time,&timer->stop_time,&timer->pause_time,&timer->resume_time};
        for (size_t i = 0; i < sizeof(names)/sizeof(*names); ++i) {
            const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document,node->id,names[i]);
            if (field != NULL) *values[i] = field->value.numbers[0];
        }
    }
    if (processor->kind == SULFUR_AUDIO_NODE_CONVOLVER || processor->kind == SULFUR_AUDIO_NODE_WAVESHAPER)
        return audio_processor_samples(conversion,node,processor);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_sound_definition(struct conversion *conversion,const sulfur_x3d_node *node,
    sulfur_scene_node *definition,uint32_t depth,uint32_t *out)
{
    sulfur_x3d *model = conversion->model;
    const bool destination = strcmp(node->type,"AudioDestination") == 0;
    const bool advanced = strcmp(node->type,"SpatialSound") == 0;
    const bool stream = strcmp(node->type,"StreamAudioDestination") == 0;
    const sulfur_audio_node_kind processor = x3d_internal_audio_processor_kind(node->type);
    if (processor == 0) x3d_internal_inspect_fields(conversion,node,destination ?
        "description enabled gain channelCountMode channelInterpretation maxChannelCount mediaDeviceID" : advanced ?
        "description enabled gain direction intensity location priority spatialize referenceDistance maxDistance rolloffFactor "
        "distanceModel coneInnerAngle coneOuterAngle coneOuterGain dopplerEnabled enableHRTF" :
        "direction intensity location maxBack maxFront minBack minFront priority spatialize description enabled");
    struct x3d_sound entry = {.enabled = x3d_internal_document_boolean(conversion,node,"enabled"),.destination = destination,
        .intensity = x3d_internal_document_number(conversion,node,"intensity",1),
        .priority = x3d_internal_document_number(conversion,node,"priority",0),.emitter = sulfur_scene_audio_emitter_default(),
        .processor.kind = processor,.stream_destination = stream};
    sulfur_scene_audio_emitter *emitter = &entry.emitter;
    if (processor == 0) emitter->gain = x3d_internal_document_number(conversion,node,"gain",1);
    if (!(isfinite(emitter->gain) && emitter->gain >= 0))
        return x3d_internal_invalid_field(conversion,node,"gain","Audio gain must be finite and nonnegative");
    if (!(entry.intensity >= 0 && entry.intensity <= 1)) {
        x3d_internal_conversion_warning(conversion,node,"intensity","Sound intensity must be between 0 and 1",SULFUR_X3D_DIAGNOSTIC_FIELD, true);
        entry.intensity = fmaxf(0,fminf(1,isfinite(entry.intensity) ? entry.intensity : 1));
    }
    if (!(entry.priority >= 0 && entry.priority <= 1))
        return x3d_internal_invalid_field(conversion,node,"priority","Sound priority must be between 0 and 1");
    sulfur_time_sensor_inputs timer;
    if (processor != 0) {
        const sulfur_status parsed = audio_processor_fields(conversion,node,&entry.processor,&timer);
        if (parsed != SULFUR_STATUS_SUCCESS) return parsed;
        if (!stream && x3d_internal_audio_processor_timed(processor)) definition->time_sensor = &timer;
        if (stream) {
            entry.device = strdup(audio_string(conversion,node,"mediaDeviceID",""));
            if (entry.device == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            const sulfur_status identifiers = read_stream_identifiers(conversion,node,&entry.identifiers);
            if (identifiers != SULFUR_STATUS_SUCCESS) {
                free(entry.device);
                x3d_internal_destroy_stream_identifiers(&entry.identifiers);
                return identifiers;
            }
        }
    } else if (destination) {
        const char *mode = audio_string(conversion,node,"channelCountMode","MAX");
        entry.channel_mode = strcmp(mode,"EXPLICIT") == 0 ? SULFUR_AUDIO_CHANNELS_EXPLICIT :
            strcmp(mode,"CLAMPED_MAX") == 0 ? SULFUR_AUDIO_CHANNELS_CLAMPED_MAX : SULFUR_AUDIO_CHANNELS_MAX;
        if (!x3d_internal_token_in("EXPLICIT CLAMPED_MAX MAX",mode))
            return x3d_internal_invalid_field(conversion,node,"channelCountMode","Unknown audio channel count mode");
        const char *interpretation = audio_string(conversion,node,"channelInterpretation","SPEAKERS");
        if (strcmp(interpretation,"DISCRETE") == 0)
            x3d_internal_unsupported(conversion,node,"channelInterpretation","The host renderer uses speaker channel routing");
        else if (strcmp(interpretation,"SPEAKERS") != 0)
            return x3d_internal_invalid_field(conversion,node,"channelInterpretation","Unknown audio channel interpretation");
        const sulfur_x3d_field *maximum = sulfur_x3d_find_field(conversion->document,node->id,"maxChannelCount");
        if (maximum != NULL && maximum->value.integers[0] < 0)
            return x3d_internal_invalid_field(conversion,node,"maxChannelCount","Audio channel count must be nonnegative");
        entry.max_channels = maximum != NULL ? (uint32_t)maximum->value.integers[0] : 2;
        entry.device = strdup(audio_string(conversion,node,"mediaDeviceID",""));
        if (entry.device == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    } else {
        const sulfur_vec3f location = x3d_internal_document_vector(conversion,node,"location",(sulfur_vec3f){0});
        const sulfur_vec3f direction = x3d_internal_document_vector(conversion,node,"direction",(sulfur_vec3f){0,0,1});
        emitter->location = (sulfur_vec3d){location.x,location.y,location.z};
        emitter->direction = (sulfur_vec3d){direction.x,direction.y,direction.z};
        if (!(sulfur_vec3d_length_sq(emitter->direction) > 0)) emitter->direction = (sulfur_vec3d){0,0,1};
        emitter->spatialize = x3d_internal_document_boolean(conversion,node,"spatialize");
        if (advanced) {
            const char *model_name = audio_string(conversion,node,"distanceModel","INVERSE");
            const sulfur_x3d_field *inner = sulfur_x3d_find_field(conversion->document,node->id,"coneInnerAngle");
            const sulfur_x3d_field *outer = sulfur_x3d_find_field(conversion->document,node->id,"coneOuterAngle");
            const double full = 2.0 * SULFUR_MATH_PI_F64;
            emitter->profile = (sulfur_audio_spatial_profile){
                .distance_model = strcmp(model_name,"LINEAR") == 0 ? SULFUR_AUDIO_DISTANCE_LINEAR :
                    strcmp(model_name,"EXPONENTIAL") == 0 ? SULFUR_AUDIO_DISTANCE_EXPONENTIAL : SULFUR_AUDIO_DISTANCE_INVERSE,
                .rolloff = x3d_internal_document_number(conversion,node,"rolloffFactor",1),
                .cone_inner_angle = inner == NULL ? full : fmin(full,inner->value.numbers[0]),
                .cone_outer_angle = outer == NULL ? full : fmin(full,outer->value.numbers[0]),
                .cone_outer_gain = x3d_internal_document_number(conversion,node,"coneOuterGain",0),
            };
            if (!x3d_internal_token_in("LINEAR EXPONENTIAL INVERSE",model_name))
                return x3d_internal_invalid_field(conversion,node,"distanceModel","Unknown audio distance model");
            if (!sulfur_audio_spatial_profile_valid(&emitter->profile) ||
                (inner != NULL && inner->value.numbers[0] > full + 0.00002) ||
                (outer != NULL && outer->value.numbers[0] > full + 0.00002))
                return x3d_internal_invalid_field(conversion,node,"coneOuterAngle","Invalid cone angles, outer gain, or rolloff");
            emitter->min_front = emitter->min_back = x3d_internal_document_number(conversion,node,"referenceDistance",1);
            emitter->max_front = emitter->max_back = x3d_internal_document_number(conversion,node,"maxDistance",10000);
            if (!(emitter->min_front >= 0 && emitter->max_front >= emitter->min_front && isfinite(emitter->max_front)))
                return x3d_internal_invalid_field(conversion,node,"maxDistance","Maximum distance must be finite and at least the reference distance");
            entry.hrtf = audio_flag(conversion,node,"enableHRTF");
            entry.doppler = audio_flag(conversion,node,"dopplerEnabled");
        } else {
            emitter->min_front = x3d_internal_document_number(conversion,node,"minFront",1);
            emitter->min_back = x3d_internal_document_number(conversion,node,"minBack",1);
            emitter->max_front = x3d_internal_document_number(conversion,node,"maxFront",10);
            emitter->max_back = x3d_internal_document_number(conversion,node,"maxBack",10);
            if (!(emitter->min_front >= 0 && emitter->min_back >= 0 && emitter->max_front >= emitter->min_front &&
                emitter->max_back >= emitter->min_back)) {
                x3d_internal_conversion_warning(conversion,node,"maxFront","Sound ranges need 0 <= minimum <= maximum",SULFUR_X3D_DIAGNOSTIC_FIELD, true);
                emitter->min_front = fmax(0,emitter->min_front);
                emitter->min_back = fmax(0,emitter->min_back);
                emitter->max_front = fmax(emitter->min_front,emitter->max_front);
                emitter->max_back = fmax(emitter->min_back,emitter->max_back);
            }
        }
    }
    uint32_t group;
    sulfur_status status = sulfur_scene_add_definition(model->scene,definition,&group);
    if (status == SULFUR_STATUS_SUCCESS) *out = group;
    uint32_t outputs[SULFUR_AUDIO_MAX_CHANNELS], feedback[SULFUR_AUDIO_MAX_CHANNELS];
    unsigned inputs = 0, output_count = 0, feedback_count = 0;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(conversion->document,node->first_child);
        child != NULL && status == SULFUR_STATUS_SUCCESS; child = sulfur_x3d_get_node(conversion->document,child->next_sibling)) {
        if (x3d_internal_metadata_node(child)) continue;
        const bool output = child->container_field != NULL && strcmp(child->container_field,"outputs") == 0;
        uint32_t input = UINT32_MAX;
        if (output && (processor != SULFUR_AUDIO_NODE_CHANNEL_SPLITTER || x3d_internal_audio_processor_kind(child->type) == 0)) {
            x3d_internal_unsupported(conversion,child,"containerField","A splitter output must target a supported audio processing or channel node");
        } else if (!output && x3d_internal_audio_source_node(child->type) && (x3d_internal_version_four(conversion) || inputs == 0)) {
            uint32_t clip;
            status = x3d_internal_audio_clip_definition(conversion,child,&clip);
            if (status == SULFUR_STATUS_SUCCESS && clip != UINT32_MAX) input = model->audio_clips[clip].definition;
        } else if (x3d_internal_audio_processor_kind(child->type) != 0 ||
            (destination && x3d_internal_token_in("Sound SpatialSound",child->type))) {
            status = x3d_internal_spatial_definition(conversion,child,output ? "outputs" : "children",depth+1,&input);
        } else {
            x3d_internal_unsupported(conversion,child,NULL,"Unsupported sound graph input");
        }
        if (status == SULFUR_STATUS_SUCCESS && input != UINT32_MAX) {
            if ((output && output_count == SULFUR_AUDIO_MAX_CHANNELS) ||
                (processor == SULFUR_AUDIO_NODE_CHANNEL_MERGER && inputs == SULFUR_AUDIO_MAX_CHANNELS)) {
                status = x3d_internal_invalid_field(conversion,child,"containerField","Too many Audio graph channels");
                break;
            }
            bool back_edge = false;
            if (child->use != NULL && !output && processor != 0 && x3d_internal_audio_processor_kind(child->type) != 0) {
                for (const sulfur_x3d_node *parent = node; parent != NULL && !back_edge;
                    parent = sulfur_x3d_get_node(conversion->document,parent->parent)) {
                    back_edge = parent->id == child->use_target;
                }
            }
            if (back_edge) {
                if (feedback_count == SULFUR_AUDIO_MAX_CHANNELS)
                    status = x3d_internal_invalid_field(conversion,child,"USE","Too many audio feedback inputs");
                else feedback[feedback_count++] = input;
            } else {
                uint32_t edge;
                status = sulfur_scene_add_definition_child(model->scene,group,input,&edge);
            }
            if (output) outputs[output_count++] = input;
            else ++inputs;
        }
    }
    entry.processor.input_count = inputs;
    if (status == SULFUR_STATUS_SUCCESS && output_count != 0) {
        entry.processor.outputs = malloc(output_count * sizeof(*outputs));
        if (entry.processor.outputs == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else {
            memcpy(entry.processor.outputs,outputs,output_count * sizeof(*outputs));
            entry.processor.output_count = output_count;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && feedback_count != 0) {
        entry.processor.feedback_inputs = malloc(feedback_count*sizeof(*feedback));
        if (entry.processor.feedback_inputs == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
        else {
            memcpy(entry.processor.feedback_inputs,feedback,feedback_count*sizeof(*feedback));
            entry.processor.feedback_count = feedback_count;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && model->sound_count == model->sound_capacity) {
        const uint32_t capacity = model->sound_capacity == 0 ? 4 : model->sound_capacity * 2;
        struct x3d_sound *sounds = realloc(model->sounds,capacity * sizeof(*sounds));
        if (sounds == NULL) {
            free(entry.device);
            free(entry.processor.outputs);
            free(entry.processor.feedback_inputs);
            free(entry.processor.samples);
            x3d_internal_destroy_stream_identifiers(&entry.identifiers);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        model->sounds = sounds;
        model->sound_capacity = capacity;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        entry.definition = group;
        model->sounds[model->sound_count++] = entry;
        *out = group;
    } else {
        free(entry.device);
        free(entry.processor.outputs);
        free(entry.processor.feedback_inputs);
        free(entry.processor.samples);
        x3d_internal_destroy_stream_identifiers(&entry.identifiers);
    }
    return status;
}
