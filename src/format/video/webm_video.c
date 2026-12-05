#include <sulfur/format/video/webm.h>

#include <stdlib.h>

struct sulfur_webm_video_stream {
    sulfur_webm_reader *reader;
    sulfur_video_decoder *decoder;
    uint64_t track;
    bool drained, failed;
};

sulfur_status sulfur_webm_video_stream_create(sulfur_webm_reader *reader, uint64_t track,
    const sulfur_video_context *context, const sulfur_video_codec_config *config,
    const char *preferred_backend, bool allow_fallback, sulfur_webm_video_stream **stream)
{
    const sulfur_webm_info *info = sulfur_webm_reader_info(reader);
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
    sulfur_video_codec_config requested = *config;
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
            const sulfur_video_packet packet = {
                .data = source.data, .size = source.size, .timestamp_ns = source.timestamp_ns,
                .duration_ns = source.duration_ns, .keyframe = source.keyframe,
            };
            status = sulfur_video_decoder_submit(stream->decoder, &packet);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            stream->failed = true;
            return status;
        }
    }
}
