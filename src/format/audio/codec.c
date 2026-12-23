#include "codec_internal.h"

#include <stdlib.h>
#include <string.h>

enum { ENCODE_CHUNK_FRAMES = 1024 };

struct sulfur_audio_decoder {
    sulfur_audio_decoder_information info;
    void *state;
    const void *source;
    void (*release_source)(const void *, void *);
    void *source_user;
};

struct sulfur_audio_encoder {
    const sulfur_audio_codec *codec;
    void *state;
    sulfur_audio_format format;
    sulfur_audio_buffer *scratch;
    sulfur_audio_buffer_view scratch_view;
    audio_codec_output output;
    bool finished;
};

sulfur_status audio_codec_output_append(audio_codec_output *output, const void *bytes, size_t size)
{
    if (size > SIZE_MAX - output->size) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (output->size + size > output->capacity) {
        size_t capacity = output->capacity == 0U ? 4096U : output->capacity;
        while (capacity < output->size + size) {
            capacity = capacity > SIZE_MAX / 2U ? output->size + size : capacity * 2U;
        }
        unsigned char *grown = realloc(output->bytes, capacity);
        if (grown == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        output->bytes = grown;
        output->capacity = capacity;
    }
    if (bytes != NULL && size > 0U) {
        memcpy(output->bytes + output->size, bytes, size);
    }
    output->size += size;
    return SULFUR_STATUS_SUCCESS;
}

bool audio_codec_ogg_first_packet(const unsigned char *data, size_t size, const unsigned char **packet,
                                  size_t *packet_size)
{
    enum { OGG_PAGE_HEADER = 27 };
    if (size < OGG_PAGE_HEADER || memcmp(data, "OggS", 4) != 0 || data[4] != 0U) {
        return false;
    }
    size_t segments = data[26];
    if (size < OGG_PAGE_HEADER + segments) {
        return false;
    }
    size_t length = 0U;
    for (size_t index = 0U; index < segments; index++) {
        length += data[OGG_PAGE_HEADER + index];
        if (data[OGG_PAGE_HEADER + index] < 255U) {
            break;
        }
    }
    size_t start = OGG_PAGE_HEADER + segments;
    *packet = data + start;
    *packet_size = length < size - start ? length : size - start;
    return true;
}

bool audio_codec_vorbis_channels(uint32_t count, sulfur_audio_channel *channels)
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
    static const sulfur_audio_channel orders[8][8] = {
        {C},
        {L, R},
        {L, C, R},
        {L, R, BL, BR},
        {L, C, R, BL, BR},
        {L, C, R, BL, BR, LFE},
        {L, C, R, SL, SR, BC, LFE},
        {L, C, R, SL, SR, BL, BR, LFE},
    };
    if (count == 0U || count > 8U) {
        return false;
    }
    memcpy(channels, orders[count - 1U], count * sizeof(channels[0]));
    return true;
}

bool audio_codec_channel_positions(const sulfur_audio_format *format, const sulfur_audio_channel *order,
                                   uint32_t *positions)
{
    if (format->channel_count == 1U) {
        positions[0] = 0U;
        return true;
    }
    for (uint32_t source = 0U; source < format->channel_count; source++) {
        uint32_t found = format->channel_count;
        for (uint32_t target = 0U; target < format->channel_count; target++) {
            if (order[target] == format->channels[source]) {
                found = target;
            }
        }
        for (uint32_t earlier = 0U; earlier < source && found < format->channel_count; earlier++) {
            if (positions[earlier] == found) {
                found = format->channel_count;
            }
        }
        if (found == format->channel_count) {
            return false;
        }
        positions[source] = found;
    }
    return true;
}

float audio_codec_quality(const sulfur_audio_encoder_options *options, float fallback)
{
    if (options->quality <= 0.0f) {
        return fallback;
    }
    return options->quality < 1.0f ? options->quality : 1.0f;
}

static bool decodes(const sulfur_audio_codec *codec)
{
    return codec != NULL && codec->recognize != NULL && codec->open != NULL && codec->decode != NULL &&
           codec->seek != NULL && codec->close != NULL;
}

static bool encodes(const sulfur_audio_codec *codec)
{
    return codec != NULL && codec->begin_encode != NULL && codec->encode != NULL && codec->finish_encode != NULL &&
           codec->end_encode != NULL;
}

static bool same_rate_and_channels(const sulfur_audio_format *first, const sulfur_audio_format *second)
{
    return first->sample_rate == second->sample_rate && first->channel_count == second->channel_count &&
           memcmp(first->channels, second->channels, first->channel_count * sizeof(first->channels[0])) == 0;
}

sulfur_status sulfur_audio_decoder_open(const sulfur_audio_codec *const *codecs, size_t codec_count,
                                        const void *data, size_t size, sulfur_audio_decoder **decoder)
{
    if (decoder != NULL) {
        *decoder = NULL;
    }
    if (codecs == NULL || data == NULL || decoder == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < codec_count; index++) {
        const sulfur_audio_codec *codec = codecs[index];
        if (!decodes(codec) || !codec->recognize(data, size)) {
            continue;
        }
        sulfur_audio_decoder *created = calloc(1, sizeof(*created));
        if (created == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        created->info.codec = codec;
        sulfur_status status = codec->open(data, size, &created->info.format, &created->info.frame_count,
                                           &created->state);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(created);
            return status;
        }
        *decoder = created;
        return SULFUR_STATUS_SUCCESS;
    }
    return SULFUR_STATUS_UNSUPPORTED;
}

void audio_decoder_own_source(sulfur_audio_decoder *decoder, const void *data,
    void (*release)(const void *, void *), void *user)
{
    decoder->source = data;
    decoder->release_source = release;
    decoder->source_user = user;
}

void sulfur_audio_decoder_destroy(sulfur_audio_decoder *decoder)
{
    if (decoder == NULL) {
        return;
    }
    decoder->info.codec->close(decoder->state);
    if (decoder->release_source != NULL) {
        decoder->release_source(decoder->source, decoder->source_user);
    }
    free(decoder);
}

sulfur_status sulfur_audio_decoder_get_information(const sulfur_audio_decoder *decoder, sulfur_audio_decoder_information *info)
{
    if (decoder == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = decoder->info;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_decoder_read(sulfur_audio_decoder *decoder, const sulfur_audio_buffer_view *destination,
                                        size_t *frames_read)
{
    if (frames_read != NULL) {
        *frames_read = 0U;
    }
    if (decoder == NULL || destination == NULL || frames_read == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(destination);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!same_rate_and_channels(&destination->format, &decoder->info.format)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    size_t done = 0U;
    while (done < destination->frames) {
        sulfur_audio_buffer_view decoded;
        status = decoder->info.codec->decode(decoder->state, destination->frames - done, &decoded);
        if (status != SULFUR_STATUS_SUCCESS || decoded.frames == 0U) {
            break;
        }
        sulfur_audio_buffer_view part;
        status = sulfur_audio_buffer_view_slice(destination, done, decoded.frames, &part);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_buffer_view_convert(&decoded, &part);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        done += decoded.frames;
    }
    *frames_read = done;
    return status;
}

static sulfur_status decode_remaining(sulfur_audio_decoder *decoder, const sulfur_audio_format *interleaved,
                                      audio_codec_output *samples, size_t limit, size_t *frames)
{
    size_t frame_size = 0U;
    sulfur_audio_format_frame_size(interleaved, &frame_size);
    *frames = 0U;
    for (;;) {
        size_t remaining = limit / frame_size - *frames;
        const size_t capacity = remaining < ENCODE_CHUNK_FRAMES ? remaining + 1U : ENCODE_CHUNK_FRAMES;
        sulfur_status status = audio_codec_output_append(samples, NULL, capacity * frame_size);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_audio_buffer_view chunk = {
            .format = *interleaved,
            .planes = {samples->bytes + *frames * frame_size},
            .frames = capacity,
        };
        size_t read = 0U;
        status = sulfur_audio_decoder_read(decoder, &chunk, &read);
        if (read > remaining) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        *frames += read;
        samples->size = *frames * frame_size;
        if (status != SULFUR_STATUS_SUCCESS || read < capacity) {
            return status;
        }
    }
}

sulfur_status sulfur_audio_decoder_create_resource_limited(sulfur_audio_decoder *decoder,
    const sulfur_audio_format *format, size_t max_bytes, sulfur_audio_resource **resource)
{
    if (resource != NULL) {
        *resource = NULL;
    }
    if (decoder == NULL || resource == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_format target = format != NULL ? *format : decoder->info.format;
    if (sulfur_audio_format_validate(&target) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!same_rate_and_channels(&target, &decoder->info.format)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_audio_format interleaved = target;
    interleaved.layout = SULFUR_AUDIO_INTERLEAVED;
    audio_codec_output samples = {0};
    size_t frames = 0U;
    sulfur_status status = decode_remaining(decoder, &interleaved, &samples, max_bytes, &frames);
    if (status == SULFUR_STATUS_SUCCESS && frames == 0U) {
        status = SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_audio_buffer *planar = NULL;
    sulfur_audio_buffer_view view = {.format = interleaved, .planes = {samples.bytes}, .frames = frames};
    if (status == SULFUR_STATUS_SUCCESS && target.layout == SULFUR_AUDIO_PLANAR) {
        sulfur_audio_buffer_view planar_view;
        status = sulfur_audio_buffer_create(&target, frames, &planar);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_audio_buffer_get_view(planar, &planar_view);
            status = sulfur_audio_buffer_view_convert(&view, &planar_view);
            view = planar_view;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_resource_create(&view, resource);
    }
    sulfur_audio_buffer_destroy(planar);
    free(samples.bytes);
    return status;
}

sulfur_status sulfur_audio_decoder_create_resource(sulfur_audio_decoder *decoder, const sulfur_audio_format *format,
                                                   sulfur_audio_resource **resource)
{
    return sulfur_audio_decoder_create_resource_limited(decoder, format, SIZE_MAX, resource);
}

sulfur_status sulfur_audio_decoder_seek(sulfur_audio_decoder *decoder, uint64_t frame)
{
    if (decoder == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return decoder->info.codec->seek(decoder->state, frame);
}

sulfur_status sulfur_audio_decoder_feed(sulfur_audio_decoder *decoder, sulfur_audio_source *source, bool loop,
                                        size_t *frames_fed)
{
    if (frames_fed != NULL) {
        *frames_fed = 0U;
    }
    size_t space = 0U;
    if (decoder == NULL || frames_fed == NULL ||
        sulfur_audio_source_stream_writable(source, &space) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_format format;
    sulfur_audio_source_get_format(source, &format);
    if (!same_rate_and_channels(&format, &decoder->info.format)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    bool rewound = false;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    while (space > 0U && status == SULFUR_STATUS_SUCCESS) {
        sulfur_audio_buffer_view decoded;
        status = decoder->info.codec->decode(decoder->state, space, &decoded);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (decoded.frames == 0U) {
            if (!loop || rewound) {
                status = sulfur_audio_source_stream_end(source);
                break;
            }
            status = decoder->info.codec->seek(decoder->state, 0U);
            rewound = true;
            continue;
        }
        rewound = false;
        size_t written = 0U;
        status = sulfur_audio_source_stream_write(source, &decoded, &written);
        *frames_fed += written;
        space -= written;
    }
    return status;
}

sulfur_status sulfur_audio_encoder_create(const sulfur_audio_codec *codec, const sulfur_audio_format *format,
                                          sulfur_audio_encoder **encoder)
{
    return sulfur_audio_encoder_create_with_options(codec, format, NULL, encoder);
}

sulfur_status sulfur_audio_encoder_create_with_options(const sulfur_audio_codec *codec,
                                                       const sulfur_audio_format *format,
                                                       const sulfur_audio_encoder_options *options,
                                                       sulfur_audio_encoder **encoder)
{
    const sulfur_audio_encoder_options defaults = {0};
    if (encoder != NULL) {
        *encoder = NULL;
    }
    if (codec == NULL || format == NULL || encoder == NULL ||
        sulfur_audio_format_validate(format) != SULFUR_STATUS_SUCCESS ||
        (options != NULL && (options->quality < 0.0f || options->quality > 1.0f))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!encodes(codec)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_audio_encoder *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->codec = codec;
    created->format = *format;
    sulfur_status status = sulfur_audio_buffer_create(format, ENCODE_CHUNK_FRAMES, &created->scratch);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_get_view(created->scratch, &created->scratch_view);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = codec->begin_encode(format, options != NULL ? options : &defaults, &created->output,
                                     &created->state);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_buffer_destroy(created->scratch);
        free(created->output.bytes);
        free(created);
        return status;
    }
    *encoder = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_encoder_destroy(sulfur_audio_encoder *encoder)
{
    if (encoder == NULL) {
        return;
    }
    encoder->codec->end_encode(encoder->state);
    sulfur_audio_buffer_destroy(encoder->scratch);
    free(encoder->output.bytes);
    free(encoder);
}

sulfur_status sulfur_audio_encoder_write(sulfur_audio_encoder *encoder, const sulfur_audio_buffer_view *source)
{
    if (encoder == NULL || source == NULL || encoder->finished) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(source);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!same_rate_and_channels(&source->format, &encoder->format)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (source->format.sample_type == encoder->format.sample_type &&
        source->format.layout == encoder->format.layout) {
        return encoder->codec->encode(encoder->state, source, &encoder->output);
    }
    for (size_t done = 0U; done < source->frames && status == SULFUR_STATUS_SUCCESS;) {
        size_t frames = source->frames - done < ENCODE_CHUNK_FRAMES ? source->frames - done : ENCODE_CHUNK_FRAMES;
        sulfur_audio_buffer_view part;
        sulfur_audio_buffer_view converted;
        status = sulfur_audio_buffer_view_slice(source, done, frames, &part);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_buffer_view_slice(&encoder->scratch_view, 0U, frames, &converted);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_buffer_view_convert(&part, &converted);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = encoder->codec->encode(encoder->state, &converted, &encoder->output);
        }
        done += frames;
    }
    return status;
}

sulfur_status sulfur_audio_encoder_record(sulfur_audio_encoder *encoder, sulfur_audio_stream *capture,
                                          size_t max_frames, size_t *frames_recorded)
{
    if (frames_recorded != NULL) {
        *frames_recorded = 0U;
    }
    size_t available;
    if (encoder == NULL || encoder->finished || frames_recorded == NULL ||
        sulfur_audio_stream_readable(capture, &available) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_format format;
    sulfur_audio_stream_get_format(capture, &format);
    if (!same_rate_and_channels(&encoder->format, &format)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    size_t remaining = available < max_frames ? available : max_frames;
    while (remaining != 0U) {
        sulfur_audio_buffer_view block = encoder->scratch_view;
        block.frames = remaining < block.frames ? remaining : block.frames;
        size_t count;
        sulfur_status status = sulfur_audio_stream_read(capture, &block, &count);
        if (status != SULFUR_STATUS_SUCCESS || count == 0U) {
            return status;
        }
        block.frames = count;
        status = sulfur_audio_encoder_write(encoder, &block);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        *frames_recorded += count;
        remaining -= count;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_encoder_finish(sulfur_audio_encoder *encoder, const void **data, size_t *size)
{
    if (encoder == NULL || data == NULL || size == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!encoder->finished) {
        sulfur_status status = encoder->codec->finish_encode(encoder->state, &encoder->output);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        encoder->finished = true;
    }
    *data = encoder->output.bytes;
    *size = encoder->output.size;
    return SULFUR_STATUS_SUCCESS;
}
