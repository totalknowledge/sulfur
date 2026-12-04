#include <sulfur/audio.h>

#include <string.h>

sulfur_status sulfur_audio_sample_size(sulfur_audio_sample_type sample_type, size_t *bytes)
{
    if (bytes == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    switch (sample_type) {
    case SULFUR_AUDIO_SAMPLE_U8:
        *bytes = 1U;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_AUDIO_SAMPLE_S16:
        *bytes = 2U;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_AUDIO_SAMPLE_S24:
        *bytes = 3U;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_AUDIO_SAMPLE_S24_32:
    case SULFUR_AUDIO_SAMPLE_S32:
    case SULFUR_AUDIO_SAMPLE_F32:
        *bytes = 4U;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_AUDIO_SAMPLE_F64:
        *bytes = 8U;
        return SULFUR_STATUS_SUCCESS;
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_audio_format_validate(const sulfur_audio_format *format)
{
    size_t sample_bytes = 0U;
    if (format == NULL || sulfur_audio_sample_size(format->sample_type, &sample_bytes) != SULFUR_STATUS_SUCCESS ||
        (format->layout != SULFUR_AUDIO_INTERLEAVED && format->layout != SULFUR_AUDIO_PLANAR) ||
        format->sample_rate == 0U || format->channel_count == 0U ||
        format->channel_count > SULFUR_AUDIO_MAX_CHANNELS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool seen[SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_RIGHT + 1] = {0};
    for (uint32_t channel = 0U; channel < format->channel_count; channel++) {
        sulfur_audio_channel position = format->channels[channel];
        if (position < SULFUR_AUDIO_CHANNEL_UNPOSITIONED || position > SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_RIGHT) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (position != SULFUR_AUDIO_CHANNEL_UNPOSITIONED && seen[position]) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        seen[position] = true;
    }
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_audio_format_equal(const sulfur_audio_format *first, const sulfur_audio_format *second)
{
    return first != NULL && second != NULL && first->sample_type == second->sample_type &&
           first->layout == second->layout && first->sample_rate == second->sample_rate &&
           first->channel_count == second->channel_count && first->channel_count <= SULFUR_AUDIO_MAX_CHANNELS &&
           memcmp(first->channels, second->channels, first->channel_count * sizeof(first->channels[0])) == 0;
}

sulfur_status sulfur_audio_format_frame_size(const sulfur_audio_format *format, size_t *bytes)
{
    size_t sample_bytes = 0U;
    if (bytes == NULL || sulfur_audio_format_validate(format) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_sample_size(format->sample_type, &sample_bytes);
    *bytes = sample_bytes * format->channel_count;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_format_storage_size(const sulfur_audio_format *format, size_t frames,
                                               size_t *bytes)
{
    size_t frame_bytes = 0U;
    if (bytes == NULL || sulfur_audio_format_frame_size(format, &frame_bytes) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (frames > SIZE_MAX / frame_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *bytes = frames * frame_bytes;
    return SULFUR_STATUS_SUCCESS;
}

static size_t plane_count(const sulfur_audio_format *format)
{
    return format->layout == SULFUR_AUDIO_PLANAR ? format->channel_count : 1U;
}

static size_t frame_stride(const sulfur_audio_format *format)
{
    size_t sample_bytes = 0U;
    sulfur_audio_sample_size(format->sample_type, &sample_bytes);
    return format->layout == SULFUR_AUDIO_PLANAR ? sample_bytes : sample_bytes * format->channel_count;
}

sulfur_status sulfur_audio_buffer_view_validate(const sulfur_audio_buffer_view *view)
{
    if (view == NULL || sulfur_audio_format_validate(&view->format) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t planes = plane_count(&view->format);
    for (size_t plane = 0U; plane < planes; plane++) {
        if (view->planes[plane] == NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (view->frames > SIZE_MAX / frame_stride(&view->format)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_buffer_view_slice(const sulfur_audio_buffer_view *view, size_t first_frame,
                                             size_t frames, sulfur_audio_buffer_view *slice)
{
    sulfur_status status = sulfur_audio_buffer_view_validate(view);
    if (status != SULFUR_STATUS_SUCCESS || slice == NULL) {
        return status != SULFUR_STATUS_SUCCESS ? status : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (first_frame > view->frames || frames > view->frames - first_frame) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_audio_buffer_view result = *view;
    size_t offset = first_frame * frame_stride(&view->format);
    size_t planes = plane_count(&view->format);
    for (size_t plane = 0U; plane < planes; plane++) {
        unsigned char *start = view->planes[plane];
        result.planes[plane] = start + offset;
    }
    result.frames = frames;
    *slice = result;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_buffer_view_silence(const sulfur_audio_buffer_view *view)
{
    sulfur_status status = sulfur_audio_buffer_view_validate(view);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    int silence = view->format.sample_type == SULFUR_AUDIO_SAMPLE_U8 ? 128 : 0;
    size_t bytes = view->frames * frame_stride(&view->format);
    size_t planes = plane_count(&view->format);
    for (size_t plane = 0U; plane < planes; plane++) {
        memset(view->planes[plane], silence, bytes);
    }
    return SULFUR_STATUS_SUCCESS;
}
