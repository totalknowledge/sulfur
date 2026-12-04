#include "codec_internal.h"

#include <sulfur/format/audio/flac.h>

#include <FLAC/metadata.h>
#include <FLAC/stream_decoder.h>
#include <FLAC/stream_encoder.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    FLAC_MAX_CHANNELS = 8,
    FLAC_MASK_SPEAKERS = 18,
    FLAC_ENCODE_FRAMES = 1024,
    FLAC_DEFAULT_LEVEL = 5,
    FLAC_MAX_LEVEL = 8,
    ID3_HEADER_SIZE = 10,
};

static const char mask_tag[] = "WAVEFORMATEXTENSIBLE_CHANNEL_MASK";

typedef struct flac_decoder {
    FLAC__StreamDecoder *decoder;
    const unsigned char *data;
    size_t size;
    size_t position;
    sulfur_audio_format format;
    uint32_t bits;
    uint32_t mask;
    uint64_t frame_count;
    size_t frame_size;
    unsigned char *block;
    size_t block_capacity;
    size_t block_frames;
    size_t block_offset;
    bool has_info;
    bool corrupt;
    bool at_end;
} flac_decoder;

typedef struct flac_encoder {
    FLAC__StreamEncoder *encoder;
    FLAC__StreamMetadata *comments;
    audio_codec_output *output;
    size_t position;
    sulfur_status status;
    uint32_t bits;
    uint32_t channel_count;
    uint32_t positions[FLAC_MAX_CHANNELS];
    int32_t converted[FLAC_ENCODE_FRAMES * FLAC_MAX_CHANNELS];
    FLAC__int32 ordered[FLAC_ENCODE_FRAMES * FLAC_MAX_CHANNELS];
} flac_encoder;

static size_t id3_size(const unsigned char *data, size_t size)
{
    if (size < ID3_HEADER_SIZE || memcmp(data, "ID3", 3) != 0) {
        return 0U;
    }
    size_t length = ((size_t)(data[6] & 0x7FU) << 21U) | ((size_t)(data[7] & 0x7FU) << 14U) |
                    ((size_t)(data[8] & 0x7FU) << 7U) | (size_t)(data[9] & 0x7FU);
    return ID3_HEADER_SIZE + length + ((data[5] & 0x10U) != 0U ? ID3_HEADER_SIZE : 0U);
}

static bool native_flac(const unsigned char *data, size_t size)
{
    size_t skip = id3_size(data, size);
    return skip <= size && size - skip >= 4U && memcmp(data + skip, "fLaC", 4) == 0;
}

static bool ogg_flac(const unsigned char *data, size_t size)
{
    const unsigned char *packet = NULL;
    size_t packet_size = 0U;
    return audio_codec_ogg_first_packet(data, size, &packet, &packet_size) && packet_size >= 5U &&
           memcmp(packet, "\x7F" "FLAC", 5) == 0;
}

static bool flac_recognize(const unsigned char *data, size_t size)
{
    return native_flac(data, size) || ogg_flac(data, size);
}

static bool default_channels(uint32_t count, sulfur_audio_channel *channels)
{
    enum {
        L = SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
        R = SULFUR_AUDIO_CHANNEL_FRONT_RIGHT,
        C = SULFUR_AUDIO_CHANNEL_FRONT_CENTER,
        LFE = SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY,
        BL = SULFUR_AUDIO_CHANNEL_BACK_LEFT,
        BR = SULFUR_AUDIO_CHANNEL_BACK_RIGHT,
        BC = SULFUR_AUDIO_CHANNEL_BACK_CENTER,
        SL = SULFUR_AUDIO_CHANNEL_SIDE_LEFT,
        SR = SULFUR_AUDIO_CHANNEL_SIDE_RIGHT,
    };
    static const sulfur_audio_channel orders[FLAC_MAX_CHANNELS][FLAC_MAX_CHANNELS] = {
        {C},
        {L, R},
        {L, R, C},
        {L, R, BL, BR},
        {L, R, C, BL, BR},
        {L, R, C, LFE, BL, BR},
        {L, R, C, LFE, BC, SL, SR},
        {L, R, C, LFE, BL, BR, SL, SR},
    };
    if (count == 0U || count > FLAC_MAX_CHANNELS) {
        return false;
    }
    memcpy(channels, orders[count - 1U], count * sizeof(channels[0]));
    return true;
}

static void channels_from_mask(uint32_t mask, sulfur_audio_format *format)
{
    uint32_t channel = 0U;
    for (uint32_t bit = 0U; bit < FLAC_MASK_SPEAKERS && channel < format->channel_count; bit++) {
        if ((mask & (1U << bit)) != 0U) {
            format->channels[channel++] = (sulfur_audio_channel)(bit + 1U);
        }
    }
    for (; channel < format->channel_count; channel++) {
        format->channels[channel] = SULFUR_AUDIO_CHANNEL_UNPOSITIONED;
    }
}

static FLAC__StreamDecoderReadStatus read_bytes(const FLAC__StreamDecoder *stream, FLAC__byte buffer[],
                                                size_t *bytes, void *user)
{
    (void)stream;
    flac_decoder *decoder = user;
    size_t available = decoder->size - decoder->position;
    *bytes = *bytes < available ? *bytes : available;
    if (*bytes == 0U) {
        return FLAC__STREAM_DECODER_READ_STATUS_END_OF_STREAM;
    }
    memcpy(buffer, decoder->data + decoder->position, *bytes);
    decoder->position += *bytes;
    return FLAC__STREAM_DECODER_READ_STATUS_CONTINUE;
}

static FLAC__StreamDecoderSeekStatus seek_bytes(const FLAC__StreamDecoder *stream, FLAC__uint64 offset, void *user)
{
    (void)stream;
    flac_decoder *decoder = user;
    if (offset > decoder->size) {
        return FLAC__STREAM_DECODER_SEEK_STATUS_ERROR;
    }
    decoder->position = (size_t)offset;
    return FLAC__STREAM_DECODER_SEEK_STATUS_OK;
}

static FLAC__StreamDecoderTellStatus tell_bytes(const FLAC__StreamDecoder *stream, FLAC__uint64 *offset, void *user)
{
    (void)stream;
    *offset = ((flac_decoder *)user)->position;
    return FLAC__STREAM_DECODER_TELL_STATUS_OK;
}

static FLAC__StreamDecoderLengthStatus length_bytes(const FLAC__StreamDecoder *stream, FLAC__uint64 *length,
                                                    void *user)
{
    (void)stream;
    *length = ((flac_decoder *)user)->size;
    return FLAC__STREAM_DECODER_LENGTH_STATUS_OK;
}

static FLAC__bool at_end_of_bytes(const FLAC__StreamDecoder *stream, void *user)
{
    (void)stream;
    flac_decoder *decoder = user;
    return decoder->position >= decoder->size;
}

static FLAC__StreamDecoderWriteStatus write_block(const FLAC__StreamDecoder *stream, const FLAC__Frame *frame,
                                                  const FLAC__int32 *const buffer[], void *user)
{
    (void)stream;
    flac_decoder *decoder = user;
    uint32_t channels = decoder->format.channel_count;
    size_t frames = frame->header.blocksize;
    if (frame->header.channels != channels || frame->header.bits_per_sample != decoder->bits) {
        decoder->corrupt = true;
        return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
    }
    if (frames > decoder->block_capacity) {
        unsigned char *grown = realloc(decoder->block, frames * decoder->frame_size);
        if (grown == NULL) {
            return FLAC__STREAM_DECODER_WRITE_STATUS_ABORT;
        }
        decoder->block = grown;
        decoder->block_capacity = frames;
    }
    if (decoder->format.sample_type == SULFUR_AUDIO_SAMPLE_S16) {
        int16_t *samples = (int16_t *)decoder->block;
        uint32_t shift = 16U - decoder->bits;
        for (size_t index = 0U; index < frames; index++) {
            for (uint32_t channel = 0U; channel < channels; channel++) {
                samples[index * channels + channel] = (int16_t)((uint32_t)buffer[channel][index] << shift);
            }
        }
    } else {
        int32_t *samples = (int32_t *)decoder->block;
        uint32_t shift = 32U - decoder->bits;
        for (size_t index = 0U; index < frames; index++) {
            for (uint32_t channel = 0U; channel < channels; channel++) {
                samples[index * channels + channel] = (int32_t)((uint32_t)buffer[channel][index] << shift);
            }
        }
    }
    decoder->block_frames = frames;
    decoder->block_offset = 0U;
    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}

static bool tag_matches(const FLAC__byte *entry, size_t length)
{
    for (size_t index = 0U; index < length; index++) {
        int character = entry[index];
        if (character >= 'a' && character <= 'z') {
            character -= 'a' - 'A';
        }
        if (character != mask_tag[index]) {
            return false;
        }
    }
    return true;
}

static uint32_t parse_mask(const FLAC__StreamMetadata_VorbisComment *comments)
{
    size_t tag_length = sizeof(mask_tag) - 1U;
    for (FLAC__uint32 index = 0U; index < comments->num_comments; index++) {
        const FLAC__StreamMetadata_VorbisComment_Entry *entry = &comments->comments[index];
        if (entry->length <= tag_length + 1U || entry->length > tag_length + 16U ||
            !tag_matches(entry->entry, tag_length) || entry->entry[tag_length] != '=') {
            continue;
        }
        char value[17] = {0};
        memcpy(value, entry->entry + tag_length + 1U, entry->length - tag_length - 1U);
        return (uint32_t)strtoul(value, NULL, 0);
    }
    return 0U;
}

static void read_metadata(const FLAC__StreamDecoder *stream, const FLAC__StreamMetadata *metadata, void *user)
{
    (void)stream;
    flac_decoder *decoder = user;
    if (metadata->type == FLAC__METADATA_TYPE_STREAMINFO) {
        const FLAC__StreamMetadata_StreamInfo *info = &metadata->data.stream_info;
        decoder->bits = info->bits_per_sample;
        decoder->format = (sulfur_audio_format){
            .sample_type = info->bits_per_sample <= 16U ? SULFUR_AUDIO_SAMPLE_S16 : SULFUR_AUDIO_SAMPLE_S32,
            .layout = SULFUR_AUDIO_INTERLEAVED,
            .sample_rate = info->sample_rate,
            .channel_count = info->channels,
        };
        decoder->frame_count = info->total_samples == 0U ? SULFUR_AUDIO_UNKNOWN_FRAME_COUNT : info->total_samples;
        decoder->has_info = true;
    } else if (metadata->type == FLAC__METADATA_TYPE_VORBIS_COMMENT) {
        decoder->mask = parse_mask(&metadata->data.vorbis_comment);
    }
}

static void report_error(const FLAC__StreamDecoder *stream, FLAC__StreamDecoderErrorStatus error, void *user)
{
    (void)stream;
    (void)error;
    ((flac_decoder *)user)->corrupt = true;
}

static void flac_close(void *state)
{
    flac_decoder *decoder = state;
    FLAC__stream_decoder_delete(decoder->decoder);
    free(decoder->block);
    free(decoder);
}

static sulfur_status flac_open(const unsigned char *data, size_t size, sulfur_audio_format *format,
                               uint64_t *frame_count, void **state)
{
    flac_decoder *decoder = calloc(1, sizeof(*decoder));
    if (decoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    decoder->data = data;
    decoder->size = size;
    decoder->decoder = FLAC__stream_decoder_new();
    if (decoder->decoder == NULL) {
        free(decoder);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    FLAC__stream_decoder_set_metadata_respond(decoder->decoder, FLAC__METADATA_TYPE_VORBIS_COMMENT);
    FLAC__StreamDecoderInitStatus init =
        ogg_flac(data, size)
            ? FLAC__stream_decoder_init_ogg_stream(decoder->decoder, read_bytes, seek_bytes, tell_bytes,
                                                   length_bytes, at_end_of_bytes, write_block, read_metadata,
                                                   report_error, decoder)
            : FLAC__stream_decoder_init_stream(decoder->decoder, read_bytes, seek_bytes, tell_bytes, length_bytes,
                                               at_end_of_bytes, write_block, read_metadata, report_error, decoder);
    if (init != FLAC__STREAM_DECODER_INIT_STATUS_OK) {
        flac_close(decoder);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (!FLAC__stream_decoder_process_until_end_of_metadata(decoder->decoder) || !decoder->has_info ||
        decoder->format.channel_count == 0U || decoder->format.channel_count > FLAC_MAX_CHANNELS ||
        decoder->format.sample_rate == 0U || decoder->bits < 4U || decoder->bits > 32U) {
        flac_close(decoder);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (decoder->mask != 0U) {
        channels_from_mask(decoder->mask, &decoder->format);
    } else {
        default_channels(decoder->format.channel_count, decoder->format.channels);
    }
    sulfur_audio_format_frame_size(&decoder->format, &decoder->frame_size);
    *format = decoder->format;
    *frame_count = decoder->frame_count;
    *state = decoder;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status flac_decode(void *state, size_t frames, sulfur_audio_buffer_view *decoded)
{
    flac_decoder *decoder = state;
    *decoded = (sulfur_audio_buffer_view){.format = decoder->format};
    while (!decoder->at_end && decoder->block_offset == decoder->block_frames) {
        decoder->block_frames = 0U;
        decoder->block_offset = 0U;
        if (!FLAC__stream_decoder_process_single(decoder->decoder)) {
            return decoder->corrupt ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_ALLOCATION_FAILED;
        }
        if (FLAC__stream_decoder_get_state(decoder->decoder) == FLAC__STREAM_DECODER_END_OF_STREAM) {
            decoder->at_end = decoder->block_frames == 0U;
        }
    }
    size_t available = decoder->block_frames - decoder->block_offset;
    size_t count = frames < available ? frames : available;
    decoded->planes[0] = decoder->block + decoder->block_offset * decoder->frame_size;
    decoded->frames = count;
    decoder->block_offset += count;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status flac_seek(void *state, uint64_t frame)
{
    flac_decoder *decoder = state;
    if (decoder->frame_count != SULFUR_AUDIO_UNKNOWN_FRAME_COUNT && frame >= decoder->frame_count) {
        if (frame > decoder->frame_count) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        decoder->block_frames = 0U;
        decoder->block_offset = 0U;
        decoder->at_end = true;
        return SULFUR_STATUS_SUCCESS;
    }
    decoder->block_frames = 0U;
    decoder->block_offset = 0U;
    decoder->at_end = false;
    if (!FLAC__stream_decoder_seek_absolute(decoder->decoder, frame)) {
        FLAC__stream_decoder_flush(decoder->decoder);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

static FLAC__StreamEncoderWriteStatus write_bytes(const FLAC__StreamEncoder *stream, const FLAC__byte bytes[],
                                                  size_t size, uint32_t samples, uint32_t current_frame, void *user)
{
    (void)stream;
    (void)samples;
    (void)current_frame;
    flac_encoder *encoder = user;
    audio_codec_output *output = encoder->output;
    size_t overlap = output->size - encoder->position < size ? output->size - encoder->position : size;
    if (overlap > 0) {
        memcpy(output->bytes + encoder->position, bytes, overlap);
    }
    if (encoder->status == SULFUR_STATUS_SUCCESS) {
        encoder->status = audio_codec_output_append(output, bytes + overlap, size - overlap);
    }
    encoder->position += size;
    return encoder->status == SULFUR_STATUS_SUCCESS ? FLAC__STREAM_ENCODER_WRITE_STATUS_OK
                                                    : FLAC__STREAM_ENCODER_WRITE_STATUS_FATAL_ERROR;
}

static FLAC__StreamEncoderSeekStatus seek_output(const FLAC__StreamEncoder *stream, FLAC__uint64 offset, void *user)
{
    (void)stream;
    flac_encoder *encoder = user;
    if (offset > encoder->output->size) {
        return FLAC__STREAM_ENCODER_SEEK_STATUS_ERROR;
    }
    encoder->position = (size_t)offset;
    return FLAC__STREAM_ENCODER_SEEK_STATUS_OK;
}

static FLAC__StreamEncoderTellStatus tell_output(const FLAC__StreamEncoder *stream, FLAC__uint64 *offset, void *user)
{
    (void)stream;
    *offset = ((flac_encoder *)user)->position;
    return FLAC__STREAM_ENCODER_TELL_STATUS_OK;
}

static uint32_t bits_for(sulfur_audio_sample_type sample_type)
{
    switch (sample_type) {
    case SULFUR_AUDIO_SAMPLE_U8: return 8U;
    case SULFUR_AUDIO_SAMPLE_S16: return 16U;
    case SULFUR_AUDIO_SAMPLE_S32: return 32U;
    default: return 24U;
    }
}

static bool mask_order(const sulfur_audio_format *format, uint32_t *mask)
{
    *mask = 0U;
    uint32_t previous = 0U;
    for (uint32_t index = 0U; index < format->channel_count; index++) {
        uint32_t channel = (uint32_t)format->channels[index];
        if (channel == SULFUR_AUDIO_CHANNEL_UNPOSITIONED) {
            previous = FLAC_MASK_SPEAKERS + 1U;
            continue;
        }
        if (channel > FLAC_MASK_SPEAKERS || channel <= previous) {
            return false;
        }
        *mask |= 1U << (channel - 1U);
        previous = channel;
    }
    return true;
}

static void flac_end_encode(void *state)
{
    flac_encoder *encoder = state;
    if (encoder == NULL) {
        return;
    }
    if (encoder->encoder != NULL) {
        FLAC__stream_encoder_delete(encoder->encoder);
    }
    if (encoder->comments != NULL) {
        FLAC__metadata_object_delete(encoder->comments);
    }
    free(encoder);
}

static sulfur_status describe_mask(flac_encoder *encoder, uint32_t mask)
{
    char entry_text[sizeof(mask_tag) + 16U];
    int length = snprintf(entry_text, sizeof(entry_text), "%s=0x%X", mask_tag, mask);
    FLAC__StreamMetadata_VorbisComment_Entry entry = {
        .length = (FLAC__uint32)length,
        .entry = (FLAC__byte *)entry_text,
    };
    encoder->comments = FLAC__metadata_object_new(FLAC__METADATA_TYPE_VORBIS_COMMENT);
    if (encoder->comments == NULL ||
        !FLAC__metadata_object_vorbiscomment_append_comment(encoder->comments, entry, true)) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    FLAC__StreamMetadata *blocks[] = {encoder->comments};
    return FLAC__stream_encoder_set_metadata(encoder->encoder, blocks, 1U) ? SULFUR_STATUS_SUCCESS
                                                                          : SULFUR_STATUS_ALLOCATION_FAILED;
}

static sulfur_status flac_begin_encode(const sulfur_audio_format *format, const sulfur_audio_encoder_options *options,
                                       audio_codec_output *output, void **state)
{
    if (format->channel_count > FLAC_MAX_CHANNELS) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    flac_encoder *encoder = calloc(1, sizeof(*encoder));
    if (encoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    encoder->output = output;
    encoder->channel_count = format->channel_count;
    encoder->bits = bits_for(format->sample_type);
    encoder->encoder = FLAC__stream_encoder_new();
    if (encoder->encoder == NULL) {
        free(encoder);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_audio_channel order[FLAC_MAX_CHANNELS];
    uint32_t mask = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    default_channels(format->channel_count, order);
    if (!audio_codec_channel_positions(format, order, encoder->positions)) {
        if (!mask_order(format, &mask)) {
            flac_end_encode(encoder);
            return SULFUR_STATUS_UNSUPPORTED;
        }
        for (uint32_t channel = 0U; channel < format->channel_count; channel++) {
            encoder->positions[channel] = channel;
        }
        status = describe_mask(encoder, mask);
    }
    float quality = audio_codec_quality(options, (float)FLAC_DEFAULT_LEVEL / FLAC_MAX_LEVEL);
    FLAC__StreamEncoder *stream = encoder->encoder;
    bool subset = encoder->bits <= 24U && format->sample_rate <= 655350U;
    if (status == SULFUR_STATUS_SUCCESS &&
        (!FLAC__stream_encoder_set_channels(stream, format->channel_count) ||
         !FLAC__stream_encoder_set_bits_per_sample(stream, encoder->bits) ||
         !FLAC__stream_encoder_set_sample_rate(stream, format->sample_rate) ||
         !FLAC__stream_encoder_set_streamable_subset(stream, subset) ||
         !FLAC__stream_encoder_set_compression_level(stream, (uint32_t)(quality * FLAC_MAX_LEVEL + 0.5f)) ||
         FLAC__stream_encoder_init_stream(stream, write_bytes, seek_output, tell_output, NULL, encoder) !=
             FLAC__STREAM_ENCODER_INIT_STATUS_OK)) {
        status = encoder->status != SULFUR_STATUS_SUCCESS ? encoder->status : SULFUR_STATUS_UNSUPPORTED;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        flac_end_encode(encoder);
        return status;
    }
    *state = encoder;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status flac_encode(void *state, const sulfur_audio_buffer_view *source, audio_codec_output *output)
{
    (void)output;
    flac_encoder *encoder = state;
    uint32_t channels = encoder->channel_count;
    uint32_t shift = 32U - encoder->bits;
    for (size_t done = 0U; done < source->frames && encoder->status == SULFUR_STATUS_SUCCESS;) {
        size_t frames = source->frames - done < FLAC_ENCODE_FRAMES ? source->frames - done : FLAC_ENCODE_FRAMES;
        sulfur_audio_buffer_view part;
        sulfur_status status = sulfur_audio_buffer_view_slice(source, done, frames, &part);
        sulfur_audio_buffer_view converted = {.format = source->format, .planes = {encoder->converted}, .frames = frames};
        converted.format.sample_type = SULFUR_AUDIO_SAMPLE_S32;
        converted.format.layout = SULFUR_AUDIO_INTERLEAVED;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_buffer_view_convert(&part, &converted);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        for (size_t frame = 0U; frame < frames; frame++) {
            for (uint32_t channel = 0U; channel < channels; channel++) {
                encoder->ordered[frame * channels + encoder->positions[channel]] =
                    encoder->converted[frame * channels + channel] >> shift;
            }
        }
        if (!FLAC__stream_encoder_process_interleaved(encoder->encoder, encoder->ordered, (uint32_t)frames) &&
            encoder->status == SULFUR_STATUS_SUCCESS) {
            encoder->status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
        done += frames;
    }
    return encoder->status;
}

static sulfur_status flac_finish_encode(void *state, audio_codec_output *output)
{
    (void)output;
    flac_encoder *encoder = state;
    if (!FLAC__stream_encoder_finish(encoder->encoder) && encoder->status == SULFUR_STATUS_SUCCESS) {
        encoder->status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return encoder->status;
}

static const sulfur_audio_codec flac_codec = {
    .recognize = flac_recognize,
    .open = flac_open,
    .decode = flac_decode,
    .seek = flac_seek,
    .close = flac_close,
    .begin_encode = flac_begin_encode,
    .encode = flac_encode,
    .finish_encode = flac_finish_encode,
    .end_encode = flac_end_encode,
};

const sulfur_audio_codec *sulfur_audio_flac_codec(void)
{
    return &flac_codec;
}
