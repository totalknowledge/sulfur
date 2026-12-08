#include "audio_internal.h"

#include <math.h>
#include <string.h>

typedef struct sample_cursor {
    sulfur_audio_sample_type sample_type;
    size_t sample_bytes;
    size_t frame_stride;
    size_t channel_offset;
    bool planar;
} sample_cursor;

static bool little_endian(void)
{
    const uint16_t probe = 1U;
    unsigned char bytes[sizeof(probe)];
    memcpy(bytes, &probe, sizeof(probe));
    return bytes[0] == 1U;
}

static sample_cursor cursor_for(const sulfur_audio_format *format)
{
    sample_cursor cursor = {.sample_type = format->sample_type, .planar = format->layout == SULFUR_AUDIO_PLANAR};
    sulfur_audio_sample_size(format->sample_type, &cursor.sample_bytes);
    cursor.frame_stride = cursor.planar ? cursor.sample_bytes : cursor.sample_bytes * format->channel_count;
    cursor.channel_offset = cursor.planar ? 0U : cursor.sample_bytes;
    return cursor;
}

static unsigned char *sample_address(const sulfur_audio_buffer_view *view, const sample_cursor *cursor,
                                     uint32_t channel, size_t frame)
{
    unsigned char *plane = view->planes[cursor->planar ? channel : 0U];
    return plane + frame * cursor->frame_stride + (size_t)channel * cursor->channel_offset;
}

static int32_t read_s24(const unsigned char *bytes)
{
    uint32_t value = little_endian()
                         ? (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8U | (uint32_t)bytes[2] << 16U
                         : (uint32_t)bytes[2] | (uint32_t)bytes[1] << 8U | (uint32_t)bytes[0] << 16U;
    return (int32_t)(value ^ 0x800000U) - 0x800000;
}

static void write_s24(unsigned char *bytes, int32_t sample)
{
    uint32_t value = (uint32_t)sample & 0xFFFFFFU;
    unsigned char low = (unsigned char)(value & 0xFFU);
    unsigned char middle = (unsigned char)((value >> 8U) & 0xFFU);
    unsigned char high = (unsigned char)(value >> 16U);
    bytes[0] = little_endian() ? low : high;
    bytes[1] = middle;
    bytes[2] = little_endian() ? high : low;
}

static double read_sample(const unsigned char *address, sulfur_audio_sample_type sample_type)
{
    switch (sample_type) {
    case SULFUR_AUDIO_SAMPLE_U8:
        return ((double)address[0] - 128.0) / 128.0;
    case SULFUR_AUDIO_SAMPLE_S16: {
        int16_t value;
        memcpy(&value, address, sizeof(value));
        return value / 32768.0;
    }
    case SULFUR_AUDIO_SAMPLE_S24:
        return read_s24(address) / 8388608.0;
    case SULFUR_AUDIO_SAMPLE_S24_32: {
        int32_t value;
        memcpy(&value, address, sizeof(value));
        return ((int32_t)(((uint32_t)value & 0xFFFFFFU) ^ 0x800000U) - 0x800000) / 8388608.0;
    }
    case SULFUR_AUDIO_SAMPLE_S32: {
        int32_t value;
        memcpy(&value, address, sizeof(value));
        return value / 2147483648.0;
    }
    case SULFUR_AUDIO_SAMPLE_F32: {
        float value;
        memcpy(&value, address, sizeof(value));
        return value;
    }
    case SULFUR_AUDIO_SAMPLE_F64: {
        double value;
        memcpy(&value, address, sizeof(value));
        return value;
    }
    }
    return 0.0;
}

static int64_t quantize(double sample, double scale)
{
    if (isnan(sample)) {
        return 0;
    }
    double scaled = nearbyint(sample * scale);
    if (scaled >= scale) {
        return (int64_t)scale - 1;
    }
    if (scaled < -scale) {
        return -(int64_t)scale;
    }
    return (int64_t)scaled;
}

static void write_sample(unsigned char *address, sulfur_audio_sample_type sample_type, double sample)
{
    switch (sample_type) {
    case SULFUR_AUDIO_SAMPLE_U8:
        address[0] = (unsigned char)(quantize(sample, 128.0) + 128);
        return;
    case SULFUR_AUDIO_SAMPLE_S16: {
        int16_t value = (int16_t)quantize(sample, 32768.0);
        memcpy(address, &value, sizeof(value));
        return;
    }
    case SULFUR_AUDIO_SAMPLE_S24:
        write_s24(address, (int32_t)quantize(sample, 8388608.0));
        return;
    case SULFUR_AUDIO_SAMPLE_S24_32: {
        int32_t value = (int32_t)quantize(sample, 8388608.0);
        memcpy(address, &value, sizeof(value));
        return;
    }
    case SULFUR_AUDIO_SAMPLE_S32: {
        int32_t value = (int32_t)quantize(sample, 2147483648.0);
        memcpy(address, &value, sizeof(value));
        return;
    }
    case SULFUR_AUDIO_SAMPLE_F32: {
        float value = (float)sample;
        memcpy(address, &value, sizeof(value));
        return;
    }
    case SULFUR_AUDIO_SAMPLE_F64:
        memcpy(address, &sample, sizeof(sample));
        return;
    }
}

void sulfur_audio_apply_buffer_gain(const sulfur_audio_buffer_view *view, float gain)
{
    const sample_cursor cursor = cursor_for(&view->format);
    for (size_t frame = 0; frame < view->frames; ++frame) {
        for (uint32_t channel = 0; channel < view->format.channel_count; ++channel) {
            unsigned char *sample = sample_address(view, &cursor, channel, frame);
            write_sample(sample, cursor.sample_type, read_sample(sample, cursor.sample_type) * gain);
        }
    }
}

sulfur_status sulfur_audio_buffer_view_downmix_mono(const sulfur_audio_buffer_view *source, float *samples)
{
    const sulfur_status status = sulfur_audio_buffer_view_validate(source);
    if (status != SULFUR_STATUS_SUCCESS || samples == NULL) {
        return status != SULFUR_STATUS_SUCCESS ? status : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_audio_format *format = &source->format;
    const sample_cursor reader = cursor_for(format);
    bool audible[SULFUR_AUDIO_MAX_CHANNELS];
    uint32_t full_range = 0U;
    for (uint32_t channel = 0U; channel < format->channel_count; ++channel) {
        const sulfur_audio_speaker speaker = {.channel = format->channels[channel]};
        audible[channel] = !sulfur_audio_layout_is_low_frequency(&speaker);
        full_range += audible[channel];
    }
    const uint32_t count = full_range > 0U ? full_range : format->channel_count;
    for (size_t frame = 0U; frame < source->frames; ++frame) {
        double sum = 0.0;
        for (uint32_t channel = 0U; channel < format->channel_count; ++channel) {
            if (audible[channel] || full_range == 0U) {
                sum += read_sample(sample_address(source, &reader, channel, frame), format->sample_type);
            }
        }
        samples[frame] = (float)(sum / count);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_buffer_view_convert(const sulfur_audio_buffer_view *source,
                                               const sulfur_audio_buffer_view *destination)
{
    sulfur_status status = sulfur_audio_buffer_view_validate(source);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_view_validate(destination);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_audio_format *input = &source->format;
    const sulfur_audio_format *output = &destination->format;
    if (input->sample_rate != output->sample_rate || input->channel_count != output->channel_count ||
        memcmp(input->channels, output->channels, input->channel_count * sizeof(input->channels[0])) != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (source->frames != destination->frames) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sample_cursor reader = cursor_for(input);
    sample_cursor writer = cursor_for(output);
    if (sulfur_audio_format_equal(input, output)) {
        size_t planes = reader.planar ? input->channel_count : 1U;
        for (size_t plane = 0U; plane < planes; plane++) {
            memcpy(destination->planes[plane], source->planes[plane], source->frames * reader.frame_stride);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    for (size_t frame = 0U; frame < source->frames; frame++) {
        for (uint32_t channel = 0U; channel < input->channel_count; channel++) {
            double sample = read_sample(sample_address(source, &reader, channel, frame), input->sample_type);
            write_sample(sample_address(destination, &writer, channel, frame), output->sample_type, sample);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}
