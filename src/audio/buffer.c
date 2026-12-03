#include <sulfur/audio.h>

#include <stdlib.h>

struct sulfur_audio_buffer {
    sulfur_audio_format format;
    size_t frames;
    unsigned char *storage;
};

sulfur_status sulfur_audio_buffer_create(const sulfur_audio_format *format, size_t frames,
                                         sulfur_audio_buffer **buffer)
{
    size_t bytes = 0U;
    if (buffer == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *buffer = NULL;
    if (frames == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_format_storage_size(format, frames, &bytes);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_audio_buffer *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->storage = calloc(bytes, 1U);
    if (created->storage == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->format = *format;
    created->frames = frames;
    if (format->sample_type == SULFUR_AUDIO_SAMPLE_U8) {
        sulfur_audio_buffer_view view;
        sulfur_audio_buffer_get_view(created, &view);
        sulfur_audio_buffer_view_silence(&view);
    }
    *buffer = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_buffer_destroy(sulfur_audio_buffer *buffer)
{
    if (buffer == NULL) {
        return;
    }
    free(buffer->storage);
    free(buffer);
}

sulfur_status sulfur_audio_buffer_get_view(sulfur_audio_buffer *buffer, sulfur_audio_buffer_view *view)
{
    if (buffer == NULL || view == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_buffer_view result = {.format = buffer->format, .frames = buffer->frames};
    if (buffer->format.layout == SULFUR_AUDIO_INTERLEAVED) {
        result.planes[0] = buffer->storage;
    } else {
        size_t sample_bytes = 0U;
        sulfur_audio_sample_size(buffer->format.sample_type, &sample_bytes);
        for (uint32_t channel = 0U; channel < buffer->format.channel_count; channel++) {
            result.planes[channel] = buffer->storage + (size_t)channel * buffer->frames * sample_bytes;
        }
    }
    *view = result;
    return SULFUR_STATUS_SUCCESS;
}
