#include <sulfur/format/video/webm.h>
#include <sulfur/format/audio/webm.h>
#include <sulfur/format/video/av1.h>
#include <sulfur/video_playback.h>

#include <stdlib.h>
#include <string.h>

sulfur_status sulfur_video_av1_prepend_configuration(sulfur_video_packet *packet, const void *configuration,
    size_t configuration_size, size_t maximum, void **owned);
void sulfur_video_playback_set_backend_query(sulfur_video_playback *playback, const char *(*query)(void *));

struct sulfur_webm_video_stream {
    sulfur_webm_reader *reader;
    sulfur_video_decoder *decoder;
    uint64_t track;
    const uint8_t *configuration;
    size_t configuration_size, packet_limit;
    bool needs_configuration;
    bool drained, failed;
};

sulfur_status sulfur_webm_video_stream_create(sulfur_webm_reader *reader, uint64_t track,
    const sulfur_video_context *context, const sulfur_video_codec_configuration *config,
    const char *preferred_backend, bool allow_fallback, sulfur_webm_video_stream **stream)
{
    const sulfur_webm_information *info = sulfur_webm_reader_information(reader);
    if (!info || !stream || !context || !config) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *stream = NULL;
    const sulfur_webm_track *selected = NULL;
    for (size_t i = 0; i < info->track_count; ++i) {
        const sulfur_webm_track *candidate = sulfur_webm_reader_track(reader, i);
        if (candidate->codec == SULFUR_WEBM_AV1 && (!track || candidate->number == track)) {
            selected = candidate;
            break;
        }
    }
    if (!selected) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (selected->width > config->max_width || selected->height > config->max_height) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_webm_video_stream *created = calloc(1, sizeof(*created));
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->reader = reader;
    created->track = selected->number;
    created->packet_limit = config->max_packet_bytes;
    const uint8_t *private_data = selected->codec_private;
    if (selected->codec_private_size > 4 && private_data[0] == 0x81) {
        created->configuration = private_data + 4;
        created->configuration_size = selected->codec_private_size - 4;
        created->needs_configuration = true;
    }
    sulfur_video_codec_configuration requested = *config;
    requested.codec = SULFUR_VIDEO_CODEC_AV1;
    requested.frame.width = selected->width;
    requested.frame.height = selected->height;
    sulfur_status status = sulfur_video_decoder_create(context, &requested, preferred_backend, allow_fallback, &created->decoder);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_webm_reader_select(reader, selected->number);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_webm_video_stream_destroy(created);
        return status;
    }
    *stream = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_webm_video_stream_destroy(sulfur_webm_video_stream *stream)
{
    if (stream) {
        sulfur_video_decoder_destroy(stream->decoder);
        free(stream);
    }
}

const char *sulfur_webm_video_stream_backend(const sulfur_webm_video_stream *stream)
{
    return stream ? sulfur_video_decoder_backend(stream->decoder) : NULL;
}

sulfur_status sulfur_webm_video_stream_seek(sulfur_webm_video_stream *stream, uint64_t timestamp_ns)
{
    if (!stream) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t actual;
    sulfur_status status = sulfur_webm_reader_seek(stream->reader, stream->track, timestamp_ns, &actual);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_video_decoder_reset(stream->decoder);
        stream->failed = status != SULFUR_STATUS_SUCCESS;
        stream->drained = false;
        stream->needs_configuration = stream->configuration_size != 0;
    }
    return status;
}

sulfur_status sulfur_webm_video_stream_read(sulfur_webm_video_stream *stream, size_t packet_budget,
    sulfur_video_frame **frame, bool *eof)
{
    if (!stream || !packet_budget || !frame || !eof) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *frame = NULL;
    *eof = false;
    if (stream->failed) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    for (;;) {
        sulfur_status status = sulfur_video_decoder_receive(stream->decoder, frame);
        if (status != SULFUR_STATUS_RESOURCE_BUSY) {
            return status;
        }
        if (stream->drained) {
            *eof = true;
            return SULFUR_STATUS_SUCCESS;
        }
        if (!packet_budget) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
        --packet_budget;
        sulfur_webm_packet source;
        bool end;
        status = sulfur_webm_reader_next(stream->reader, &source, &end);
        if (status != SULFUR_STATUS_SUCCESS) {
            stream->failed = true;
            return status;
        }
        if (end) {
            status = sulfur_video_decoder_drain(stream->decoder);
            stream->drained = status == SULFUR_STATUS_SUCCESS;
        } else if (source.track != stream->track) {
            status = SULFUR_STATUS_INVALID_PROGRAM;
        } else {
            sulfur_video_packet packet = {
                .data = source.data, .size = source.size, .timestamp_ns = source.timestamp_ns,
                .duration_ns = source.duration_ns, .keyframe = source.keyframe,
            };
            void *combined = NULL;
            if (stream->needs_configuration) {
                status = sulfur_video_av1_prepend_configuration(&packet, stream->configuration,
                    stream->configuration_size, stream->packet_limit, &combined);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_video_decoder_submit(stream->decoder, &packet);
                if (status == SULFUR_STATUS_SUCCESS) {
                    stream->needs_configuration = false;
                }
            }
            free(combined);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            stream->failed = true;
            return status;
        }
    }
}

typedef struct webm_playback {
    sulfur_asset_resource resource;
    sulfur_webm_reader *video_reader, *audio_reader;
    sulfur_webm_video_stream *video;
    sulfur_webm_audio_stream *audio;
    uint64_t minimum_time, frame_duration, audio_track, audio_position;
} webm_playback;

static const char *playback_backend(void *user)
{
    const webm_playback *source = user;
    return sulfur_webm_video_stream_backend(source->video);
}

static void close_playback(void *user)
{
    webm_playback *source = user;
    sulfur_webm_audio_stream_destroy(source->audio);
    sulfur_webm_video_stream_destroy(source->video);
    sulfur_webm_reader_destroy(source->audio_reader);
    sulfur_webm_reader_destroy(source->video_reader);
    sulfur_asset_resource_release(&source->resource);
    free(source);
}

static sulfur_status seek_playback(uint64_t position, void *user)
{
    webm_playback *source = user;
    sulfur_status status = sulfur_webm_video_stream_seek(source->video, position);
    if (status == SULFUR_STATUS_SUCCESS && source->audio) {
        status = sulfur_webm_audio_stream_seek(source->audio, position);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        source->audio_position = position;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        source->minimum_time = position;
    }
    return status;
}

static sulfur_status read_video(void *user, sulfur_video_frame **frame, bool *eof)
{
    webm_playback *source = user;
    for (size_t i = 0; i < 16; ++i) {
        sulfur_status status = sulfur_webm_video_stream_read(source->video, 4, frame, eof);
        if (status != SULFUR_STATUS_SUCCESS || !*frame) {
            return status;
        }
        const sulfur_video_frame_description *desc = sulfur_video_frame_get_description(*frame);
        const uint64_t duration = desc->duration_ns ? desc->duration_ns : source->frame_duration;
        if (desc->timestamp_ns >= source->minimum_time || source->minimum_time - desc->timestamp_ns < duration) {
            return SULFUR_STATUS_SUCCESS;
        }
        sulfur_video_frame_release(*frame);
        *frame = NULL;
    }
    return SULFUR_STATUS_RESOURCE_BUSY;
}

static sulfur_status read_audio(void *user, sulfur_audio_buffer_view *samples, uint64_t *first_sample, bool *eof)
{
    webm_playback *source = user;
    if (!source->audio) {
        sulfur_webm_limits limits;
        sulfur_webm_limits_default(&limits);
        sulfur_status status = sulfur_webm_reader_open_memory(source->resource.data, source->resource.size, &limits,
            &source->audio_reader);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_webm_audio_stream_create(source->audio_reader, source->audio_track, &source->audio);
        }
        if (status == SULFUR_STATUS_SUCCESS && source->audio_position) {
            status = sulfur_webm_audio_stream_seek(source->audio, source->audio_position);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_webm_audio_stream_destroy(source->audio);
            sulfur_webm_reader_destroy(source->audio_reader);
            source->audio = NULL;
            source->audio_reader = NULL;
            return status;
        }
    }
    return sulfur_webm_audio_stream_read(source->audio, 16, samples, first_sample, eof);
}

static sulfur_status initialize_playback(webm_playback *source, const sulfur_webm_limits *limits,
    const sulfur_video_load_options *options, sulfur_video_playback **playback)
{
    sulfur_status status = sulfur_webm_reader_open_memory(source->resource.data, source->resource.size, limits,
        &source->video_reader);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_webm_information *info = sulfur_webm_reader_information(source->video_reader);
    const sulfur_webm_track *video = NULL, *audio = NULL;
    for (size_t i = 0; i < info->track_count; ++i) {
        const sulfur_webm_track *track = sulfur_webm_reader_track(source->video_reader, i);
        if (track->codec == SULFUR_WEBM_AV1 && !video) {
            video = track;
        }
        if (track->codec == SULFUR_WEBM_OPUS && !audio) {
            audio = track;
        }
    }
    if (!video) {
        return SULFUR_STATUS_UNSUPPORTED;
    }

    sulfur_video_context *context = NULL;
    status = sulfur_video_av1_context_create(&context);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_video_codec_configuration codec;
        sulfur_video_codec_configuration_default(&codec);
        status = sulfur_webm_video_stream_create(source->video_reader, video->number, context, &codec, NULL, true,
            &source->video);
    }
    sulfur_video_context_destroy(context);
    source->audio_track = audio ? audio->number : 0;
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    source->frame_duration = video->default_duration_ns ? video->default_duration_ns : 33333333;
    const sulfur_video_playback_source input = {
        .read_video = read_video, .read_audio = audio ? read_audio : NULL, .destroy = close_playback,
    };
    status = sulfur_video_playback_create_with_source(&(sulfur_video_playback_configuration){
        .queue_frames = 4, .preload_frames = 2,
        .duration_ns = info->duration_ns, .default_frame_duration_ns = source->frame_duration,
        .seek = seek_playback, .user = source,
        .events = options ? options->events : NULL, .event_id = options ? options->event_id : 0,
    }, &input, options ? options->audio : NULL, playback);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_video_playback_set_backend_query(*playback, playback_backend);
        if (options && options->muted) {
            (void)sulfur_video_playback_set_muted(*playback, true);
        }
    }
    return status;
}

static void release_playback_memory(const void *data, void *user)
{
    (void)data;
    free(user);
}

static sulfur_status load_playback(const char *location, const void *data, size_t size,
    const sulfur_video_load_options *options, sulfur_video_playback **playback)
{
    if (!playback) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *playback = NULL;
    if (!location && (!data || !size)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_webm_limits limits;
    sulfur_webm_limits_default(&limits);
    if (size > limits.max_source_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    webm_playback *source = calloc(1, sizeof(*source));
    if (!source) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (location) {
        status = sulfur_asset_load(location, limits.max_source_bytes, &source->resource);
    } else {
        void *copy = malloc(size);
        if (copy) {
            memcpy(copy, data, size);
            source->resource = (sulfur_asset_resource){copy, size, release_playback_memory, copy};
        } else {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = initialize_playback(source, &limits, options, playback);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        close_playback(source);
    }
    return status;
}

sulfur_status sulfur_video_load_with_options(const char *location, const sulfur_video_load_options *options,
    sulfur_video_playback **playback)
{
    return load_playback(location, NULL, 0, options, playback);
}

sulfur_status sulfur_video_load_memory_with_options(const void *data, size_t size, const sulfur_video_load_options *options,
    sulfur_video_playback **playback)
{
    return load_playback(NULL, data, size, options, playback);
}

sulfur_status sulfur_video_load(const char *location, sulfur_video_playback **playback)
{
    return sulfur_video_load_with_options(location, NULL, playback);
}

sulfur_status sulfur_video_load_memory(const void *data, size_t size, sulfur_video_playback **playback)
{
    return sulfur_video_load_memory_with_options(data, size, NULL, playback);
}
