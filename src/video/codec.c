#include <sulfur/video.h>

#include <stdlib.h>
#include <string.h>

struct sulfur_video_context {
    size_t count, capacity;
    sulfur_video_backend backends[];
};

typedef struct video_codec_instance {
    sulfur_video_backend backend;
    void *state;
} video_codec_instance;

struct sulfur_video_encoder { video_codec_instance instance; };
struct sulfur_video_decoder {
    video_codec_instance instance;
    sulfur_video_backend fallback;
    sulfur_video_codec_configuration config;
    bool submitted;
};

void sulfur_video_codec_configuration_default(sulfur_video_codec_configuration *config)
{
    if (config) {
        *config = (sulfur_video_codec_configuration){
            .codec = SULFUR_VIDEO_CODEC_AV1,
            .frame = {.format = SULFUR_VIDEO_I420, .color = {2, 2, 2, 0, false}},
            .fps_numerator = 30, .fps_denominator = 1,
            .rate_control = SULFUR_VIDEO_RATE_QUALITY, .bitrate_kbps = 2000,
            .quality = 32, .speed = 6, .threads = 1, .keyframe_interval = 120,
            .max_width = 4096, .max_height = 4096,
            .max_packet_bytes = 16 * 1024 * 1024, .max_frame_bytes = 64 * 1024 * 1024,
        };
    }
}

sulfur_status sulfur_video_context_create(size_t max_backends, sulfur_video_context **context)
{
    if (!context || !max_backends || max_backends > (SIZE_MAX - sizeof(**context)) / sizeof(sulfur_video_backend)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = calloc(1, sizeof(**context) + max_backends * sizeof(sulfur_video_backend));
    if (!*context) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    (*context)->capacity = max_backends;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_video_context_destroy(sulfur_video_context *context)
{
    free(context);
}

sulfur_status sulfur_video_context_register(sulfur_video_context *context, const sulfur_video_backend *backend)
{
    if (!context || !backend || !backend->name || !backend->name[0] || !backend->open || !backend->close ||
        !backend->drain || (!!backend->submit_frame != !!backend->receive_packet) ||
        (!!backend->submit_packet != !!backend->receive_frame) ||
        (!!backend->submit_packet != !!backend->reset) || (!backend->submit_frame && !backend->submit_packet)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < context->count; ++i) {
        if (!strcmp(context->backends[i].name, backend->name)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (context->count == context->capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    context->backends[context->count++] = *backend;
    return SULFUR_STATUS_SUCCESS;
}

const sulfur_video_backend *sulfur_video_context_backend(const sulfur_video_context *context, size_t index)
{
    return context && index < context->count ? &context->backends[index] : NULL;
}

static sulfur_status open_codec(video_codec_instance *instance, const sulfur_video_context *context,
    const sulfur_video_codec_configuration *config, const char *preferred, bool fallback, bool encode)
{
    if (!context || !config || !config->max_width || !config->max_height ||
        !config->max_frame_bytes || !config->max_packet_bytes || !config->threads) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (preferred) {
        for (size_t i = 0; i < context->count; ++i) {
            const sulfur_video_backend *backend = &context->backends[i];
            if (strcmp(preferred, backend->name) || (encode ? !backend->submit_frame : !backend->submit_packet)) {
                continue;
            }
            sulfur_status status = backend->open(backend->user, encode, config, &instance->state);
            if (status == SULFUR_STATUS_SUCCESS) {
                instance->backend = *backend;
                return status;
            }
            if (!fallback || status != SULFUR_STATUS_UNSUPPORTED) {
                return status;
            }
            break;
        }
        if (!fallback) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    for (size_t i = 0; i < context->count; ++i) {
        const sulfur_video_backend *backend = &context->backends[i];
        if ((preferred && (backend->hardware || !strcmp(preferred, backend->name))) ||
            (encode ? !backend->submit_frame : !backend->submit_packet)) {
            continue;
        }
        sulfur_status status = backend->open(backend->user, encode, config, &instance->state);
        if (status == SULFUR_STATUS_SUCCESS) {
            instance->backend = *backend;
            return status;
        }
        if (status != SULFUR_STATUS_UNSUPPORTED || !fallback) {
            return status;
        }
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_video_encoder_create(const sulfur_video_context *context, const sulfur_video_codec_configuration *config,
    const char *preferred_backend, bool allow_fallback, sulfur_video_encoder **encoder)
{
    if (!encoder) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *encoder = NULL;
    sulfur_video_encoder *created = calloc(1, sizeof(*created));
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = open_codec(&created->instance, context, config, preferred_backend, allow_fallback, true);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    *encoder = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_video_decoder_create(const sulfur_video_context *context, const sulfur_video_codec_configuration *config,
    const char *preferred_backend, bool allow_fallback, sulfur_video_decoder **decoder)
{
    if (!decoder) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *decoder = NULL;
    sulfur_video_decoder *created = calloc(1, sizeof(*created));
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = open_codec(&created->instance, context, config, preferred_backend, allow_fallback, false);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    if (allow_fallback && created->instance.backend.hardware) {
        for (size_t i = 0; i < context->count; ++i) {
            const sulfur_video_backend *backend = &context->backends[i];
            if (!backend->hardware && backend->submit_packet) {
                created->fallback = *backend;
                created->config = *config;
                break;
            }
        }
    }
    *decoder = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_video_encoder_destroy(sulfur_video_encoder *encoder)
{
    if (encoder) {
        encoder->instance.backend.close(encoder->instance.state);
        free(encoder);
    }
}

void sulfur_video_decoder_destroy(sulfur_video_decoder *decoder)
{
    if (decoder) {
        decoder->instance.backend.close(decoder->instance.state);
        free(decoder);
    }
}

const char *sulfur_video_encoder_backend(const sulfur_video_encoder *encoder)
{
    return encoder ? encoder->instance.backend.name : NULL;
}

const char *sulfur_video_decoder_backend(const sulfur_video_decoder *decoder)
{
    return decoder ? decoder->instance.backend.name : NULL;
}

sulfur_status sulfur_video_encoder_configuration(sulfur_video_encoder *encoder, void *data,
    size_t capacity, size_t *size)
{
    if (!encoder || !size || (!data && capacity)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *size = 0;
    return encoder->instance.backend.configuration ?
        encoder->instance.backend.configuration(encoder->instance.state, data, capacity, size) :
        SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_video_encoder_submit(sulfur_video_encoder *encoder, const sulfur_video_frame *frame)
{
    return encoder && frame ? encoder->instance.backend.submit_frame(encoder->instance.state, frame) :
        SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_video_encoder_receive(sulfur_video_encoder *encoder, sulfur_video_packet *packet)
{
    if (!encoder || !packet) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *packet = (sulfur_video_packet){0};
    return encoder->instance.backend.receive_packet(encoder->instance.state, packet);
}

sulfur_status sulfur_video_encoder_drain(sulfur_video_encoder *encoder)
{
    return encoder ? encoder->instance.backend.drain(encoder->instance.state) : SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_video_decoder_submit(sulfur_video_decoder *decoder, const sulfur_video_packet *packet)
{
    if (!decoder || !packet || !packet->data || !packet->size || packet->duration_ns > UINT64_MAX - packet->timestamp_ns) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = decoder->instance.backend.submit_packet(decoder->instance.state, packet);
    if (status == SULFUR_STATUS_UNSUPPORTED && decoder->fallback.open && (!decoder->submitted || packet->keyframe)) {
        void *fallback_state = NULL;
        status = decoder->fallback.open(decoder->fallback.user, false, &decoder->config, &fallback_state);
        if (status == SULFUR_STATUS_SUCCESS) {
            decoder->instance.backend.close(decoder->instance.state);
            decoder->instance = (video_codec_instance){decoder->fallback, fallback_state};
            decoder->fallback = (sulfur_video_backend){0};
            status = decoder->instance.backend.submit_packet(decoder->instance.state, packet);
        }
    }
    decoder->submitted |= status == SULFUR_STATUS_SUCCESS;
    return status;
}

sulfur_status sulfur_video_decoder_receive(sulfur_video_decoder *decoder, sulfur_video_frame **frame)
{
    if (!decoder || !frame) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *frame = NULL;
    return decoder->instance.backend.receive_frame(decoder->instance.state, frame);
}

sulfur_status sulfur_video_decoder_drain(sulfur_video_decoder *decoder)
{
    return decoder ? decoder->instance.backend.drain(decoder->instance.state) : SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_video_decoder_reset(sulfur_video_decoder *decoder)
{
    if (!decoder) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_status status = decoder->instance.backend.reset(decoder->instance.state);
    if (status == SULFUR_STATUS_SUCCESS) {
        decoder->submitted = false;
    }
    return status;
}
