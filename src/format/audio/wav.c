#include "codec_internal.h"

#include <sulfur/format/audio/wav.h>

#include <stdlib.h>
#include <string.h>

enum {
    WAV_FORMAT_PCM = 0x0001,
    WAV_FORMAT_IEEE_FLOAT = 0x0003,
    WAV_FORMAT_EXTENSIBLE = 0xFFFE,
    WAV_SPEAKER_COUNT = 18,
    WAV_HEADER_SIZE = 12,
    WAV_CHUNK_HEADER_SIZE = 8,
    WAV_FMT_SIZE = 16,
    WAV_FMT_EXTENSIBLE_SIZE = 40,
};

static const unsigned char subformat_suffix[14] = {0x00, 0x00, 0x00, 0x00, 0x10, 0x00, 0x80,
                                                   0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

typedef struct wav_decoder {
    const unsigned char *samples;
    sulfur_audio_format format;
    size_t frame_size;
    uint64_t frame_count;
    uint64_t position;
} wav_decoder;

typedef struct wav_encoder {
    size_t frame_size;
    size_t data_size_offset;
    uint64_t data_bytes;
} wav_encoder;

static bool little_endian(void)
{
    const uint16_t probe = 1U;
    unsigned char bytes[sizeof(probe)];
    memcpy(bytes, &probe, sizeof(probe));
    return bytes[0] == 1U;
}

static uint32_t read_u16(const unsigned char *bytes)
{
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8U;
}

static uint32_t read_u32(const unsigned char *bytes)
{
    return read_u16(bytes) | read_u16(bytes + 2) << 16U;
}

static void write_u16(unsigned char *bytes, uint32_t value)
{
    bytes[0] = (unsigned char)(value & 0xFFU);
    bytes[1] = (unsigned char)((value >> 8U) & 0xFFU);
}

static void write_u32(unsigned char *bytes, uint32_t value)
{
    write_u16(bytes, value & 0xFFFFU);
    write_u16(bytes + 2, value >> 16U);
}

static bool wav_recognize(const unsigned char *data, size_t size)
{
    return size >= WAV_HEADER_SIZE && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WAVE", 4) == 0;
}

static bool sample_type_for(uint32_t tag, uint32_t bits, sulfur_audio_sample_type *sample_type)
{
    if (tag == WAV_FORMAT_PCM) {
        switch (bits) {
        case 8U: *sample_type = SULFUR_AUDIO_SAMPLE_U8; return true;
        case 16U: *sample_type = SULFUR_AUDIO_SAMPLE_S16; return true;
        case 24U: *sample_type = SULFUR_AUDIO_SAMPLE_S24; return true;
        case 32U: *sample_type = SULFUR_AUDIO_SAMPLE_S32; return true;
        default: return false;
        }
    }
    if (tag == WAV_FORMAT_IEEE_FLOAT) {
        switch (bits) {
        case 32U: *sample_type = SULFUR_AUDIO_SAMPLE_F32; return true;
        case 64U: *sample_type = SULFUR_AUDIO_SAMPLE_F64; return true;
        default: return false;
        }
    }
    return false;
}

/* Speaker mask bit n is Sulfur channel position n + 1. Channels past the
 * mask's speakers are unpositioned. */
static void channels_from_mask(uint32_t mask, sulfur_audio_format *format)
{
    uint32_t channel = 0U;
    for (uint32_t bit = 0U; bit < WAV_SPEAKER_COUNT && channel < format->channel_count; bit++) {
        if ((mask & (1U << bit)) != 0U) {
            format->channels[channel++] = (sulfur_audio_channel)(bit + 1U);
        }
    }
    for (; channel < format->channel_count; channel++) {
        format->channels[channel] = SULFUR_AUDIO_CHANNEL_UNPOSITIONED;
    }
}

static sulfur_status parse_fmt(const unsigned char *chunk, size_t size, sulfur_audio_format *format)
{
    if (size < WAV_FMT_SIZE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t tag = read_u16(chunk);
    uint32_t channels = read_u16(chunk + 2);
    uint32_t bits = read_u16(chunk + 14);
    uint32_t mask = 0U;
    bool extensible = tag == WAV_FORMAT_EXTENSIBLE;
    if (extensible) {
        if (size < WAV_FMT_EXTENSIBLE_SIZE || read_u16(chunk + 16) < 22U ||
            memcmp(chunk + 26, subformat_suffix, sizeof(subformat_suffix)) != 0) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        mask = read_u32(chunk + 20);
        tag = read_u16(chunk + 24);
    }
    *format = (sulfur_audio_format){
        .layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = read_u32(chunk + 4),
        .channel_count = channels,
    };
    if (!sample_type_for(tag, bits, &format->sample_type)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (channels == 0U || channels > SULFUR_AUDIO_MAX_CHANNELS || format->sample_rate == 0U ||
        read_u16(chunk + 12) != channels * (bits / 8U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (extensible) {
        channels_from_mask(mask, format);
    } else if (channels <= 2U) {
        channels_from_mask(channels == 1U ? 0x4U : 0x3U, format);
    } else {
        channels_from_mask(0U, format);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status wav_open(const unsigned char *data, size_t size, sulfur_audio_format *format,
                              uint64_t *frame_count, void **state)
{
    if (!little_endian()) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const unsigned char *samples = NULL;
    size_t sample_bytes = 0U;
    bool has_format = false;
    size_t offset = WAV_HEADER_SIZE;
    while (size - offset >= WAV_CHUNK_HEADER_SIZE && samples == NULL) {
        const unsigned char *chunk = data + offset + WAV_CHUNK_HEADER_SIZE;
        size_t available = size - offset - WAV_CHUNK_HEADER_SIZE;
        size_t chunk_size = read_u32(data + offset + 4);
        if (memcmp(data + offset, "data", 4) == 0) {
            if (!has_format) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            samples = chunk;
            sample_bytes = chunk_size < available ? chunk_size : available;
            break;
        }
        if (chunk_size > available) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (memcmp(data + offset, "fmt ", 4) == 0) {
            sulfur_status status = parse_fmt(chunk, chunk_size, format);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            has_format = true;
        }
        offset += WAV_CHUNK_HEADER_SIZE + chunk_size + (chunk_size & 1U);
        if (offset > size) {
            break;
        }
    }
    if (samples == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    wav_decoder *decoder = calloc(1, sizeof(*decoder));
    if (decoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_audio_format_frame_size(format, &decoder->frame_size);
    decoder->samples = samples;
    decoder->format = *format;
    decoder->frame_count = sample_bytes / decoder->frame_size;
    *frame_count = decoder->frame_count;
    *state = decoder;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status wav_decode(void *state, size_t frames, sulfur_audio_buffer_view *decoded)
{
    wav_decoder *decoder = state;
    uint64_t remaining = decoder->frame_count - decoder->position;
    size_t count = remaining < frames ? (size_t)remaining : frames;
    const unsigned char *first = decoder->samples + decoder->position * decoder->frame_size;
    *decoded = (sulfur_audio_buffer_view){.format = decoder->format, .planes = {(void *)first}, .frames = count};
    decoder->position += count;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status wav_seek(void *state, uint64_t frame)
{
    wav_decoder *decoder = state;
    if (frame > decoder->frame_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    decoder->position = frame;
    return SULFUR_STATUS_SUCCESS;
}

static void wav_close(void *state)
{
    free(state);
}

/* Positioned channels must follow the speaker mask order and precede any
 * unpositioned channels. */
static bool mask_for(const sulfur_audio_format *format, uint32_t *mask)
{
    *mask = 0U;
    uint32_t previous = 0U;
    for (uint32_t index = 0U; index < format->channel_count; index++) {
        uint32_t channel = (uint32_t)format->channels[index];
        if (channel == SULFUR_AUDIO_CHANNEL_UNPOSITIONED) {
            previous = WAV_SPEAKER_COUNT + 1U;
            continue;
        }
        if (channel > WAV_SPEAKER_COUNT || channel <= previous) {
            return false;
        }
        *mask |= 1U << (channel - 1U);
        previous = channel;
    }
    return true;
}

static sulfur_status wav_begin_encode(const sulfur_audio_format *format, audio_codec_output *output, void **state)
{
    uint32_t tag = WAV_FORMAT_PCM;
    switch (format->sample_type) {
    case SULFUR_AUDIO_SAMPLE_U8:
    case SULFUR_AUDIO_SAMPLE_S16:
    case SULFUR_AUDIO_SAMPLE_S24:
    case SULFUR_AUDIO_SAMPLE_S32:
        break;
    case SULFUR_AUDIO_SAMPLE_F32:
    case SULFUR_AUDIO_SAMPLE_F64:
        tag = WAV_FORMAT_IEEE_FLOAT;
        break;
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint32_t mask = 0U;
    if (!little_endian() || format->layout != SULFUR_AUDIO_INTERLEAVED || !mask_for(format, &mask)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    size_t sample_size = 0U;
    sulfur_audio_sample_size(format->sample_type, &sample_size);
    uint32_t bits = (uint32_t)sample_size * 8U;
    uint32_t block_align = format->channel_count * (uint32_t)sample_size;
    uint32_t default_mask = format->channel_count == 1U ? 0x4U : format->channel_count == 2U ? 0x3U : 0U;
    bool extensible = format->channel_count > 2U || bits > 16U || mask != default_mask;
    uint32_t fmt_size = extensible ? WAV_FMT_EXTENSIBLE_SIZE : WAV_FMT_SIZE;
    unsigned char header[WAV_HEADER_SIZE + WAV_CHUNK_HEADER_SIZE + WAV_FMT_EXTENSIBLE_SIZE + WAV_CHUNK_HEADER_SIZE] = {0};
    memcpy(header, "RIFF", 4);
    memcpy(header + 8, "WAVE", 4);
    memcpy(header + 12, "fmt ", 4);
    write_u32(header + 16, fmt_size);
    write_u16(header + 20, extensible ? WAV_FORMAT_EXTENSIBLE : tag);
    write_u16(header + 22, format->channel_count);
    write_u32(header + 24, format->sample_rate);
    write_u32(header + 28, format->sample_rate * block_align);
    write_u16(header + 32, block_align);
    write_u16(header + 34, bits);
    if (extensible) {
        write_u16(header + 36, 22U);
        write_u16(header + 38, bits);
        write_u32(header + 40, mask);
        write_u16(header + 44, tag);
        memcpy(header + 46, subformat_suffix, sizeof(subformat_suffix));
    }
    size_t data_header = WAV_HEADER_SIZE + WAV_CHUNK_HEADER_SIZE + fmt_size;
    memcpy(header + data_header, "data", 4);
    wav_encoder *encoder = calloc(1, sizeof(*encoder));
    if (encoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = audio_codec_output_append(output, header, data_header + WAV_CHUNK_HEADER_SIZE);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(encoder);
        return status;
    }
    encoder->frame_size = block_align;
    encoder->data_size_offset = data_header + 4U;
    *state = encoder;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status wav_encode(void *state, const sulfur_audio_buffer_view *source, audio_codec_output *output)
{
    wav_encoder *encoder = state;
    uint64_t bytes = (uint64_t)source->frames * encoder->frame_size;
    if (bytes > UINT32_MAX - output->size - 1U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_status status = audio_codec_output_append(output, source->planes[0], (size_t)bytes);
    if (status == SULFUR_STATUS_SUCCESS) {
        encoder->data_bytes += bytes;
    }
    return status;
}

static sulfur_status wav_finish_encode(void *state, audio_codec_output *output)
{
    wav_encoder *encoder = state;
    if ((encoder->data_bytes & 1U) != 0U) {
        const unsigned char pad = 0U;
        sulfur_status status = audio_codec_output_append(output, &pad, 1U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    write_u32(output->bytes + 4, (uint32_t)(output->size - WAV_CHUNK_HEADER_SIZE));
    write_u32(output->bytes + encoder->data_size_offset, (uint32_t)encoder->data_bytes);
    return SULFUR_STATUS_SUCCESS;
}

static void wav_end_encode(void *state)
{
    free(state);
}

static const sulfur_audio_codec wav_codec = {
    .recognize = wav_recognize,
    .open = wav_open,
    .decode = wav_decode,
    .seek = wav_seek,
    .close = wav_close,
    .begin_encode = wav_begin_encode,
    .encode = wav_encode,
    .finish_encode = wav_finish_encode,
    .end_encode = wav_end_encode,
};

const sulfur_audio_codec *sulfur_audio_wav_codec(void)
{
    return &wav_codec;
}
