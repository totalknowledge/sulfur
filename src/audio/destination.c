#include "audio_internal.h"

#include <stdlib.h>

typedef enum destination_kind {
    DESTINATION_STREAM = 1,
    DESTINATION_BUFFER,
    DESTINATION_CALLBACK,
} destination_kind;

struct sulfur_audio_destination {
    destination_kind kind;
    sulfur_audio_format format;
    sulfur_audio_stream *stream;
    sulfur_audio_buffer_view target;
    sulfur_audio_destination_write_fn write;
    void *user;
    sulfur_audio_buffer *block;
    sulfur_audio_buffer_view block_view;
    uint64_t next_frame;
};

static sulfur_status create_destination(destination_kind kind, const sulfur_audio_format *format,
                                        size_t block_frames, sulfur_audio_destination **destination)
{
    sulfur_audio_destination *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (block_frames > 0U) {
        sulfur_status status = sulfur_audio_buffer_create(format, block_frames, &created->block);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(created);
            return status;
        }
        sulfur_audio_buffer_get_view(created->block, &created->block_view);
    }
    created->kind = kind;
    created->format = *format;
    *destination = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_destination_create_stream(sulfur_audio_stream *stream, size_t block_frames,
                                                     sulfur_audio_destination **destination)
{
    if (destination != NULL) {
        *destination = NULL;
    }
    size_t writable = 0U;
    if (stream == NULL || destination == NULL || block_frames == 0U ||
        sulfur_audio_stream_writable(stream, &writable) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_format format;
    sulfur_audio_stream_get_format(stream, &format);
    sulfur_status status = create_destination(DESTINATION_STREAM, &format, block_frames, destination);
    if (status == SULFUR_STATUS_SUCCESS) {
        (*destination)->stream = stream;
    }
    return status;
}

sulfur_status sulfur_audio_destination_create_buffer(const sulfur_audio_buffer_view *buffer,
                                                     sulfur_audio_destination **destination)
{
    if (destination != NULL) {
        *destination = NULL;
    }
    if (buffer == NULL || destination == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(buffer);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = create_destination(DESTINATION_BUFFER, &buffer->format, 0U, destination);
    if (status == SULFUR_STATUS_SUCCESS) {
        (*destination)->target = *buffer;
    }
    return status;
}

sulfur_status sulfur_audio_destination_create_callback(const sulfur_audio_format *format, size_t block_frames,
                                                       sulfur_audio_destination_write_fn write, void *user,
                                                       sulfur_audio_destination **destination)
{
    if (destination != NULL) {
        *destination = NULL;
    }
    if (format == NULL || write == NULL || destination == NULL || block_frames == 0U ||
        sulfur_audio_format_validate(format) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = create_destination(DESTINATION_CALLBACK, format, block_frames, destination);
    if (status == SULFUR_STATUS_SUCCESS) {
        (*destination)->write = write;
        (*destination)->user = user;
    }
    return status;
}

void sulfur_audio_destination_destroy(sulfur_audio_destination *destination)
{
    if (destination == NULL) {
        return;
    }
    sulfur_audio_buffer_destroy(destination->block);
    free(destination);
}

sulfur_status sulfur_audio_destination_get_format(const sulfur_audio_destination *destination,
                                                  sulfur_audio_format *format)
{
    if (destination == NULL || format == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *format = destination->format;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_destination_writable(const sulfur_audio_destination *destination, uint64_t *frame,
                                                size_t *frames)
{
    if (destination == NULL || frame == NULL || frames == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (destination->kind == DESTINATION_STREAM) {
        sulfur_audio_clock clock;
        sulfur_audio_stream_get_clock(destination->stream, &clock);
        *frame = clock.write_frame;
        return sulfur_audio_stream_writable(destination->stream, frames);
    }
    *frame = destination->next_frame;
    *frames = destination->kind == DESTINATION_BUFFER ? destination->target.frames - (size_t)destination->next_frame
                                                      : SIZE_MAX;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status deliver_block(sulfur_audio_destination *destination, uint64_t frame,
                                   const sulfur_audio_buffer_view *block)
{
    if (destination->kind == DESTINATION_CALLBACK) {
        return destination->write(destination->user, frame, block);
    }
    size_t written = 0U;
    return sulfur_audio_stream_write_at(destination->stream, block, frame, &written);
}

static sulfur_status render_to(sulfur_audio_mixer *mixer, sulfur_audio_destination *destination,
                                size_t max_frames, size_t native_below_frames, bool service,
                                size_t *frames_rendered)
{
    if (frames_rendered != NULL) {
        *frames_rendered = 0U;
    }
    if (mixer == NULL || destination == NULL || frames_rendered == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t frame = 0U;
    size_t writable = 0U;
    size_t queued = 0U;
    sulfur_status status;
    if (service) {
        status = sulfur_audio_playback_queue(destination->stream, &frame, &queued, &writable);
        if (status != SULFUR_STATUS_SUCCESS || max_frames == 0U || native_below_frames > max_frames ||
            max_frames > queued + writable) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        max_frames = max_frames > queued ? max_frames - queued : 0U;
    } else {
        status = sulfur_audio_destination_writable(destination, &frame, &writable);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    size_t frames = writable < max_frames ? writable : max_frames;
    if (frames > UINT64_MAX - frame) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (destination->kind == DESTINATION_BUFFER) {
        sulfur_audio_buffer_view part;
        status = sulfur_audio_buffer_view_slice(&destination->target, (size_t)frame, frames, &part);
        if (status == SULFUR_STATUS_SUCCESS && frames > 0U) {
            status = sulfur_audio_mixer_render(mixer, frame, &part);
        }
        destination->next_frame += frames;
        *frames_rendered = frames;
        return status;
    }
    size_t done = 0U;
    while (done < frames && status == SULFUR_STATUS_SUCCESS) {
        uint64_t block_frame = frame + done;
        if (service) {
            sulfur_audio_playback_queue(destination->stream, &block_frame, &queued, &writable);
        }
        size_t block_frames = frames - done < destination->block_view.frames ? frames - done
                                                                              : destination->block_view.frames;
        sulfur_audio_buffer_view block;
        sulfur_audio_buffer_view_slice(&destination->block_view, 0U, block_frames, &block);
        status = sulfur_audio_mix_block(mixer, block_frame, &block, !service || queued >= native_below_frames);
        if (status == SULFUR_STATUS_UNSUPPORTED || status == SULFUR_STATUS_INVALID_ARGUMENT ||
            status == SULFUR_STATUS_INVALID_RANGE) {
            break;
        }
        sulfur_status delivered = deliver_block(destination, block_frame, &block);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = delivered;
        }
        done += block_frames;
    }
    destination->next_frame = frame + done;
    *frames_rendered = done;
    return status;
}

sulfur_status sulfur_audio_mixer_render_to(sulfur_audio_mixer *mixer, sulfur_audio_destination *destination,
                                           size_t max_frames, size_t *frames_rendered)
{
    return render_to(mixer, destination, max_frames, 0U, false, frames_rendered);
}

sulfur_status sulfur_audio_mixer_service_stream(sulfur_audio_mixer *mixer, sulfur_audio_destination *destination,
                                                size_t target_frames, size_t native_below_frames,
                                                size_t *frames_rendered)
{
    return render_to(mixer, destination, target_frames, native_below_frames, true, frames_rendered);
}
