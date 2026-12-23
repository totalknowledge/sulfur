#include "codec_internal.h"

#include <sulfur/format/audio/opus.h>

#include <opus_multistream.h>
#include <opusenc.h>
#include <opusfile.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    OPUS_RATE = SULFUR_AUDIO_OPUS_SAMPLE_RATE,
    OPUS_SERIAL = 0x53554C46,
    OPUS_DECODE_FRAMES = 5760,
    OPUS_ENCODE_FRAMES = 1024,
};

typedef struct ogg_opus_decoder {
    OggOpusFile *file;
    sulfur_audio_format format;
    float samples[OPUS_DECODE_FRAMES * SULFUR_AUDIO_MAX_CHANNELS];
} ogg_opus_decoder;

typedef struct ogg_opus_encoder {
    OggOpusComments *comments;
    OggOpusEnc *encoder;
    audio_codec_output *output;
    sulfur_status status;
    bool discard_pages;
    uint32_t channel_count;
    uint32_t positions[SULFUR_AUDIO_MAX_CHANNELS];
    float converted[OPUS_ENCODE_FRAMES * SULFUR_AUDIO_MAX_CHANNELS];
    float ordered[OPUS_ENCODE_FRAMES * SULFUR_AUDIO_MAX_CHANNELS];
} ogg_opus_encoder;

static bool ogg_opus_recognize(const unsigned char *data, size_t size)
{
    const unsigned char *packet = NULL;
    size_t packet_size = 0U;
    return audio_codec_ogg_first_packet(data, size, &packet, &packet_size) && packet_size >= 8U &&
           memcmp(packet, "OpusHead", 8) == 0;
}

static sulfur_status ogg_opus_open(const unsigned char *data, size_t size, sulfur_audio_format *format,
                               uint64_t *frame_count, void **state)
{
    ogg_opus_decoder *decoder = calloc(1, sizeof(*decoder));
    if (decoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    int error = 0;
    decoder->file = op_open_memory(data, size, &error);
    if (decoder->file == NULL) {
        free(decoder);
        return error == OP_EIMPL || error == OP_EVERSION ? SULFUR_STATUS_UNSUPPORTED : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const OpusHead *head = op_head(decoder->file, -1);
    decoder->format = (sulfur_audio_format){
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = OPUS_RATE,
        .channel_count = (uint32_t)head->channel_count,
    };
    audio_codec_vorbis_channels(decoder->format.channel_count, decoder->format.channels);
    ogg_int64_t total = op_pcm_total(decoder->file, -1);
    *format = decoder->format;
    *frame_count = total < 0 ? SULFUR_AUDIO_UNKNOWN_FRAME_COUNT : (uint64_t)total;
    *state = decoder;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status ogg_opus_decode(void *state, size_t frames, sulfur_audio_buffer_view *decoded)
{
    ogg_opus_decoder *decoder = state;
    *decoded = (sulfur_audio_buffer_view){.format = decoder->format, .planes = {decoder->samples}};
    size_t wanted = frames < OPUS_DECODE_FRAMES ? frames : OPUS_DECODE_FRAMES;
    for (;;) {
        int link = 0;
        int count = op_read_float(decoder->file, decoder->samples,
                                  (int)(wanted * decoder->format.channel_count), &link);
        if (count == OP_HOLE) {
            continue;
        }
        if (count < 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (op_channel_count(decoder->file, link) != (int)decoder->format.channel_count) {
            return SULFUR_STATUS_SUCCESS;
        }
        decoded->frames = (size_t)count;
        return SULFUR_STATUS_SUCCESS;
    }
}

static sulfur_status ogg_opus_seek(void *state, uint64_t frame)
{
    ogg_opus_decoder *decoder = state;
    ogg_int64_t total = op_pcm_total(decoder->file, -1);
    if (total >= 0 && frame > (uint64_t)total) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return op_pcm_seek(decoder->file, (ogg_int64_t)frame) == 0 ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

static void ogg_opus_close(void *state)
{
    ogg_opus_decoder *decoder = state;
    op_free(decoder->file);
    free(decoder);
}

static int write_page(void *user, const unsigned char *bytes, opus_int32 size)
{
    ogg_opus_encoder *encoder = user;
    if (!encoder->discard_pages && encoder->status == SULFUR_STATUS_SUCCESS) {
        encoder->status = audio_codec_output_append(encoder->output, bytes, (size_t)size);
    }
    return encoder->status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}

static int close_stream(void *user)
{
    (void)user;
    return 0;
}

static void ogg_opus_end_encode(void *state)
{
    ogg_opus_encoder *encoder = state;
    if (encoder == NULL) {
        return;
    }
    if (encoder->encoder != NULL) {
        ope_encoder_destroy(encoder->encoder);
    }
    if (encoder->comments != NULL) {
        ope_comments_destroy(encoder->comments);
    }
    free(encoder);
}

static sulfur_status ogg_opus_begin_encode(const sulfur_audio_format *format, const sulfur_audio_encoder_options *options,
                                       audio_codec_output *output, void **state)
{
    ogg_opus_encoder *encoder = calloc(1, sizeof(*encoder));
    if (encoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    encoder->output = output;
    encoder->channel_count = format->channel_count;
    sulfur_audio_channel order[SULFUR_AUDIO_MAX_CHANNELS];
    if (!audio_codec_vorbis_channels(format->channel_count, order) ||
        !audio_codec_channel_positions(format, order, encoder->positions)) {
        free(encoder);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    int family = format->channel_count <= 2U ? 0 : 1;
    const OpusEncCallbacks callbacks = {.write = write_page, .close = close_stream};
    int error = 0;
    encoder->comments = ope_comments_create();
    if (encoder->comments != NULL) {
        encoder->encoder = ope_encoder_create_callbacks(&callbacks, encoder, encoder->comments,
                                                        (opus_int32)format->sample_rate, (int)format->channel_count,
                                                        family, &error);
    }
    if (encoder->encoder == NULL) {
        sulfur_status status = encoder->comments == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_UNSUPPORTED;
        ogg_opus_end_encode(encoder);
        return status;
    }
    ope_encoder_ctl(encoder->encoder, OPE_SET_SERIALNO(OPUS_SERIAL));
    opus_int32 bitrate = OPUS_AUTO;
    if (options->bitrate != 0U) {
        bitrate = options->bitrate < 500U ? 500 : options->bitrate > 512000U * format->channel_count
                                                      ? (opus_int32)(512000U * format->channel_count)
                                                      : (opus_int32)options->bitrate;
    } else if (options->quality > 0.0f) {
        bitrate = (opus_int32)(format->channel_count * (6000.0f + audio_codec_quality(options, 0.5f) * 122000.0f));
    }
    if (ope_encoder_ctl(encoder->encoder, OPUS_SET_BITRATE(bitrate)) != OPE_OK) {
        ogg_opus_end_encode(encoder);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *state = encoder;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status ogg_opus_encode(void *state, const sulfur_audio_buffer_view *source, audio_codec_output *output)
{
    (void)output;
    ogg_opus_encoder *encoder = state;
    uint32_t channels = encoder->channel_count;
    for (size_t done = 0U; done < source->frames && encoder->status == SULFUR_STATUS_SUCCESS;) {
        size_t frames = source->frames - done < OPUS_ENCODE_FRAMES ? source->frames - done : OPUS_ENCODE_FRAMES;
        sulfur_audio_buffer_view part;
        sulfur_status status = sulfur_audio_buffer_view_slice(source, done, frames, &part);
        sulfur_audio_buffer_view converted = {.format = source->format, .planes = {encoder->converted}, .frames = frames};
        converted.format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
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
                    encoder->converted[frame * channels + channel];
            }
        }
        if (ope_encoder_write_float(encoder->encoder, encoder->ordered, (int)frames) != OPE_OK &&
            encoder->status == SULFUR_STATUS_SUCCESS) {
            encoder->status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
        done += frames;
    }
    return encoder->status;
}

static sulfur_status ogg_opus_finish_encode(void *state, audio_codec_output *output)
{
    (void)output;
    ogg_opus_encoder *encoder = state;
    if (ope_encoder_drain(encoder->encoder) != OPE_OK && encoder->status == SULFUR_STATUS_SUCCESS) {
        encoder->status = SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return encoder->status;
}

static const sulfur_audio_codec ogg_opus_codec = {
    .recognize = ogg_opus_recognize,
    .open = ogg_opus_open,
    .decode = ogg_opus_decode,
    .seek = ogg_opus_seek,
    .close = ogg_opus_close,
    .begin_encode = ogg_opus_begin_encode,
    .encode = ogg_opus_encode,
    .finish_encode = ogg_opus_finish_encode,
    .end_encode = ogg_opus_end_encode,
};

const sulfur_audio_codec *sulfur_audio_opus_codec(void)
{
    return &ogg_opus_codec;
}

enum {
    REMOTE_HEADER_SIZE = 20,
    REMOTE_POSITION_SIZE = 12,
    REMOTE_MAX_FRAMES = 960,
    REMOTE_CLOCKED_FRAMES = REMOTE_MAX_FRAMES + 32,
    REMOTE_POSITIONAL = 1,
    REMOTE_STEREO = 2,
};

struct sulfur_audio_opus_sender {
    sulfur_audio_opus_stream_description desc;
    sulfur_audio_format format;
    OpusEncoder *codec;
    uint32_t latency_frames;
    uint64_t next_frame;
    bool sent;
    bool voice;
    sulfur_audio_stream *capture;
    uint64_t capture_frame;
    size_t pending_frames;
    float samples[REMOTE_MAX_FRAMES * 2U];
};

typedef struct remote_opus_packet {
    uint64_t media_frame;
    uint64_t arrival_ns;
    sulfur_vec3d position;
    size_t size;
    unsigned char data[SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE - REMOTE_HEADER_SIZE];
} remote_opus_packet;

struct sulfur_audio_opus_receiver {
    sulfur_audio_opus_stream_description desc;
    sulfur_audio_format format;
    OpusDecoder *codec;
    sulfur_audio_resampler *resampler;
    sulfur_audio_sound *sound;
    sulfur_audio_source *source;
    sulfur_audio_element *element;
    uint64_t delay_ns;
    uint64_t first_arrival_ns;
    uint64_t media_frame;
    uint64_t latest_frame;
    uint64_t next_audio_frame;
    bool buffered;
    bool playing;
    bool anchored;
    bool clocked;
    remote_opus_packet packets[SULFUR_AUDIO_OPUS_JITTER_CAPACITY];
    float samples[REMOTE_MAX_FRAMES * 2U];
    float *clocked_samples;
};

sulfur_status sulfur_audio_opus_stream_validate(const sulfur_audio_opus_stream_description *desc, bool voice)
{
    return desc != NULL && (desc->channel_count == 1U || (desc->channel_count == 2U && !desc->positional && !voice)) &&
           (desc->packet_frames == 120U || desc->packet_frames == 240U || desc->packet_frames == 480U ||
            desc->packet_frames == REMOTE_MAX_FRAMES) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_audio_format remote_format(const sulfur_audio_opus_stream_description *desc)
{
    sulfur_audio_format format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32, .layout = SULFUR_AUDIO_INTERLEAVED,
                                  .sample_rate = OPUS_RATE, .channel_count = desc->channel_count};
    audio_codec_vorbis_channels(format.channel_count, format.channels);
    return format;
}

static unsigned char remote_flags(const sulfur_audio_opus_stream_description *desc)
{
    return (desc->positional ? REMOTE_POSITIONAL : 0U) | (desc->channel_count == 2U ? REMOTE_STEREO : 0U);
}

static size_t remote_header_size(const sulfur_audio_opus_stream_description *desc)
{
    return REMOTE_HEADER_SIZE + (desc->positional ? REMOTE_POSITION_SIZE : 0U);
}

static void write_network_integer(unsigned char *bytes, size_t size, uint64_t value)
{
    while (size > 0U) {
        bytes[--size] = (unsigned char)value;
        value >>= 8U;
    }
}

static uint64_t read_network_integer(const unsigned char *bytes, size_t size)
{
    uint64_t value = 0U;
    for (size_t index = 0U; index < size; ++index) {
        value = (value << 8U) | bytes[index];
    }
    return value;
}

static sulfur_status remote_opus_status(int error)
{
    switch (error) {
    case OPUS_OK:
        return SULFUR_STATUS_SUCCESS;
    case OPUS_ALLOC_FAIL:
        return SULFUR_STATUS_ALLOCATION_FAILED;
    case OPUS_BUFFER_TOO_SMALL:
        return SULFUR_STATUS_INVALID_RANGE;
    case OPUS_BAD_ARG:
    case OPUS_INVALID_PACKET:
        return SULFUR_STATUS_INVALID_ARGUMENT;
    default:
        return SULFUR_STATUS_UNSUPPORTED;
    }
}

sulfur_status sulfur_audio_opus_sender_create(const sulfur_audio_opus_stream_description *desc,
                                               const sulfur_audio_opus_sender_options *options,
                                               sulfur_audio_opus_sender **sender)
{
    if (sender != NULL) {
        *sender = NULL;
    }
    sulfur_audio_opus_sender_options config = options != NULL ? *options : (sulfur_audio_opus_sender_options){0};
    if (sender == NULL || sulfur_audio_opus_stream_validate(desc, config.voice) != SULFUR_STATUS_SUCCESS || config.expected_loss_percent > 100U ||
        (config.bitrate != 0U && (config.bitrate < 500U || config.bitrate > 512000U)) ||
        (config.expected_loss_percent != 0U && desc->packet_frames < 480U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_opus_sender *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    int error;
    created->codec = opus_encoder_create(OPUS_RATE, (int)desc->channel_count,
                                          config.voice ? OPUS_APPLICATION_VOIP : OPUS_APPLICATION_AUDIO, &error);
    if (error == OPUS_OK && (config.bitrate != 0U || config.voice)) {
        error = opus_encoder_ctl(created->codec, OPUS_SET_BITRATE(config.bitrate != 0U ? (int)config.bitrate : 24000));
    }
    if (error == OPUS_OK && config.expected_loss_percent != 0U) {
        error = opus_encoder_ctl(created->codec, OPUS_SET_PACKET_LOSS_PERC((int)config.expected_loss_percent));
        if (error == OPUS_OK) {
            error = opus_encoder_ctl(created->codec, OPUS_SET_INBAND_FEC(1));
        }
    }
    opus_int32 latency = 0;
    if (error == OPUS_OK) {
        error = opus_encoder_ctl(created->codec, OPUS_GET_LOOKAHEAD(&latency));
    }
    if (error != OPUS_OK) {
        sulfur_audio_opus_sender_destroy(created);
        return remote_opus_status(error);
    }
    created->desc = *desc;
    created->format = remote_format(desc);
    created->latency_frames = (uint32_t)latency;
    created->voice = config.voice;
    *sender = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_opus_sender_get_latency(const sulfur_audio_opus_sender *sender, uint32_t *frames)
{
    if (sender == NULL || frames == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *frames = sender->latency_frames;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_opus_sender_get_stream(const sulfur_audio_opus_sender *sender,
    sulfur_audio_opus_stream_description *desc, bool *voice)
{
    if (sender == NULL || desc == NULL || voice == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *desc = sender->desc;
    *voice = sender->voice;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_opus_sender_destroy(sulfur_audio_opus_sender *sender)
{
    if (sender != NULL) {
        opus_encoder_destroy(sender->codec);
        free(sender);
    }
}

static sulfur_status validate_remote_encode(const sulfur_audio_opus_sender *sender, uint64_t media_frame,
                                             const sulfur_vec3d *position, const void *datagram, size_t capacity,
                                             size_t *size)
{
    if (size != NULL) {
        *size = 0U;
    }
    if (sender == NULL || datagram == NULL || size == NULL || (position != NULL) != sender->desc.positional) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (capacity <= remote_header_size(&sender->desc) || media_frame > UINT64_MAX - sender->desc.packet_frames ||
        (sender->sent && (media_frame < sender->next_frame ||
                         (media_frame - sender->next_frame) % sender->desc.packet_frames != 0U))) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (position != NULL) {
        const double axes[] = {position->x, position->y, position->z};
        for (size_t index = 0U; index < 3U; ++index) {
            double millimeters = axes[index] * 1000.0;
            if (!isfinite(millimeters) || millimeters < INT32_MIN || millimeters > INT32_MAX) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status encode_datagram(sulfur_audio_opus_sender *sender, uint64_t media_frame,
                                      const sulfur_vec3d *position, unsigned char *datagram, size_t capacity,
                                      size_t *size)
{
    size_t header_size = remote_header_size(&sender->desc);
    size_t total_limit = capacity < SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE ? capacity : SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE;
    size_t samples = (size_t)sender->desc.packet_frames * sender->desc.channel_count;
    for (size_t index = 0U; index < samples; ++index) {
        float sample = sender->samples[index];
        sender->samples[index] = isfinite(sample) ? fmaxf(-1.0f, fminf(sample, 1.0f)) : 0.0f;
    }
    int encoded = opus_encode_float(sender->codec, sender->samples, (int)sender->desc.packet_frames,
                                    datagram + header_size, (opus_int32)(total_limit - header_size));
    if (encoded <= 0) {
        return encoded == 0 ? SULFUR_STATUS_TRANSFER_FAILED : remote_opus_status(encoded);
    }
    memcpy(datagram, "SAO1", 4U);
    write_network_integer(datagram + 4U, 4U, sender->desc.stream_id);
    write_network_integer(datagram + 8U, 8U, media_frame);
    write_network_integer(datagram + 16U, 2U, sender->desc.packet_frames);
    datagram[18] = remote_flags(&sender->desc);
    datagram[19] = 0U;
    if (position != NULL) {
        const double axes[] = {position->x, position->y, position->z};
        for (size_t index = 0U; index < 3U; ++index) {
            write_network_integer(datagram + REMOTE_HEADER_SIZE + index * 4U, 4U,
                                  (uint32_t)llround(axes[index] * 1000.0));
        }
    }
    *size = header_size + (size_t)encoded;
    sender->sent = true;
    sender->next_frame = media_frame + sender->desc.packet_frames;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_opus_sender_encode(sulfur_audio_opus_sender *sender, uint64_t media_frame,
                                               const sulfur_audio_buffer_view *source, const sulfur_vec3d *position,
                                               void *datagram, size_t capacity, size_t *size)
{
    sulfur_status status = validate_remote_encode(sender, media_frame, position, datagram, capacity, size);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (sender->pending_frames != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_audio_buffer_view view = {.format = sender->format, .frames = sender->desc.packet_frames,
                                     .planes = {sender->samples}};
    status = sulfur_audio_buffer_view_convert(source, &view);
    return status == SULFUR_STATUS_SUCCESS ? encode_datagram(sender, media_frame, position, datagram, capacity, size)
                                           : status;
}

sulfur_status sulfur_audio_opus_sender_capture(sulfur_audio_opus_sender *sender, sulfur_audio_stream *capture,
                                                uint64_t media_frame, const sulfur_vec3d *position,
                                                void *datagram, size_t capacity, size_t *size)
{
    sulfur_status status = validate_remote_encode(sender, media_frame, position, datagram, capacity, size);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (capture == NULL || (sender->pending_frames != 0U &&
                           (capture != sender->capture || media_frame != sender->capture_frame))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sender->pending_frames < sender->desc.packet_frames) {
        sulfur_audio_buffer_view view = {.format = sender->format,
                                         .frames = sender->desc.packet_frames - sender->pending_frames,
                                         .planes = {sender->samples + sender->pending_frames * sender->desc.channel_count}};
        size_t count;
        status = sulfur_audio_stream_read(capture, &view, &count);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sender->capture = capture;
        sender->capture_frame = media_frame;
        sender->pending_frames += count;
        if (sender->pending_frames < sender->desc.packet_frames) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    status = encode_datagram(sender, media_frame, position, datagram, capacity, size);
    if (status == SULFUR_STATUS_SUCCESS) {
        sender->pending_frames = 0U;
        sender->capture = NULL;
    }
    return status;
}

sulfur_status sulfur_audio_opus_receiver_create(const sulfur_audio_opus_stream_description *desc, uint32_t delay_packets,
                                                 sulfur_audio_opus_receiver **receiver)
{
    if (receiver != NULL) {
        *receiver = NULL;
    }
    if (receiver == NULL || sulfur_audio_opus_stream_validate(desc, false) != SULFUR_STATUS_SUCCESS ||
        delay_packets >= SULFUR_AUDIO_OPUS_JITTER_CAPACITY) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_opus_receiver *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->desc = *desc;
    created->format = remote_format(desc);
    created->delay_ns = (uint64_t)delay_packets * desc->packet_frames * UINT64_C(1000000000) / OPUS_RATE;
    int error;
    created->codec = opus_decoder_create(OPUS_RATE, (int)desc->channel_count, &error);
    sulfur_status status = remote_opus_status(error);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_sound_create_stream(&created->format,
            desc->packet_frames + (REMOTE_CLOCKED_FRAMES - REMOTE_MAX_FRAMES), &created->sound);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_sound_get_stream(created->sound, &created->source);
    }
    if (status == SULFUR_STATUS_SUCCESS && desc->positional) {
        status = sulfur_audio_element_create_object_based(created->sound, &created->element);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_element_set_follows_sound(created->element, true);
        }
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_element_create_channel_based(created->sound, &created->element);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_opus_receiver_destroy(created);
        return status;
    }
    *receiver = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_opus_receiver_destroy(sulfur_audio_opus_receiver *receiver)
{
    if (receiver != NULL) {
        sulfur_audio_element_destroy(receiver->element);
        sulfur_audio_sound_destroy(receiver->sound);
        opus_decoder_destroy(receiver->codec);
        sulfur_audio_resampler_destroy(receiver->resampler);
        free(receiver->clocked_samples);
        free(receiver);
    }
}

sulfur_audio_element *sulfur_audio_opus_receiver_element(const sulfur_audio_opus_receiver *receiver)
{
    return receiver != NULL ? receiver->element : NULL;
}

sulfur_status sulfur_audio_opus_receiver_get_stream(const sulfur_audio_opus_receiver *receiver,
    sulfur_audio_opus_stream_description *desc)
{
    if (receiver == NULL || desc == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *desc = receiver->desc;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_opus_datagram_stream_id(const void *datagram, size_t size, uint32_t *stream_id)
{
    const unsigned char *bytes = datagram;
    if (bytes == NULL || stream_id == NULL || size <= REMOTE_HEADER_SIZE ||
        size > SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE || memcmp(bytes, "SAO1", 4U) != 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *stream_id = (uint32_t)read_network_integer(bytes + 4U, 4U);
    return SULFUR_STATUS_SUCCESS;
}

static remote_opus_packet *packet_slot(sulfur_audio_opus_receiver *receiver, uint64_t frame)
{
    return &receiver->packets[(frame / receiver->desc.packet_frames) % SULFUR_AUDIO_OPUS_JITTER_CAPACITY];
}

static double read_coordinate(const unsigned char *bytes)
{
    int64_t millimeters = (int64_t)read_network_integer(bytes, 4U);
    if (millimeters > INT32_MAX) {
        millimeters -= INT64_C(1) << 32U;
    }
    return (double)millimeters / 1000.0;
}

sulfur_status sulfur_audio_opus_receiver_push(sulfur_audio_opus_receiver *receiver, const void *datagram, size_t size,
                                               uint64_t arrival_ns)
{
    uint32_t stream_id;
    if (receiver == NULL ||
        sulfur_audio_opus_datagram_stream_id(datagram, size, &stream_id) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const unsigned char *bytes = datagram;
    uint32_t frames = receiver->desc.packet_frames;
    size_t header_size = remote_header_size(&receiver->desc);
    if (stream_id != receiver->desc.stream_id || size <= header_size || bytes[18] != remote_flags(&receiver->desc) ||
        bytes[19] != 0U || read_network_integer(bytes + 16U, 2U) != frames) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t frame = read_network_integer(bytes + 8U, 8U);
    if (frame > UINT64_MAX - frames || arrival_ns > UINT64_MAX - receiver->delay_ns) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (receiver->buffered) {
        uint64_t base = receiver->media_frame;
        if (receiver->anchored && frame < base) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        uint64_t distance = frame < base ? receiver->latest_frame - frame : frame - base;
        if (distance % frames != 0U || distance / frames >= SULFUR_AUDIO_OPUS_JITTER_CAPACITY) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    remote_opus_packet *slot = packet_slot(receiver, frame);
    if (slot->size != 0U && slot->media_frame == frame) {
        return SULFUR_STATUS_SUCCESS;
    }
    const unsigned char *packet = bytes + header_size;
    opus_int32 packet_size = (opus_int32)(size - header_size);
    opus_int16 lengths[48];
    if (opus_packet_get_nb_samples(packet, packet_size, OPUS_RATE) != (int)frames ||
        opus_packet_parse(packet, packet_size, NULL, NULL, lengths, NULL) <= 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!receiver->buffered) {
        receiver->media_frame = frame;
        receiver->latest_frame = frame;
        receiver->first_arrival_ns = arrival_ns;
        receiver->buffered = true;
    } else {
        if (frame < receiver->media_frame) {
            receiver->media_frame = frame;
        }
        if (frame > receiver->latest_frame) {
            receiver->latest_frame = frame;
        }
    }
    slot->media_frame = frame;
    slot->arrival_ns = arrival_ns;
    if (receiver->desc.positional) {
        const unsigned char *position = bytes + REMOTE_HEADER_SIZE;
        slot->position = (sulfur_vec3d){read_coordinate(position), read_coordinate(position + 4U),
                                       read_coordinate(position + 8U)};
    }
    slot->size = (size_t)packet_size;
    memcpy(slot->data, packet, slot->size);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status decode_remote_packet(sulfur_audio_opus_receiver *receiver, uint64_t presentation_ns,
                                           sulfur_audio_opus_playout_kind *kind)
{
    uint64_t frame = receiver->media_frame;
    int frames = (int)receiver->desc.packet_frames;
    remote_opus_packet *packet = packet_slot(receiver, frame);
    bool current = packet->size != 0U && packet->media_frame == frame;
    int decoded = 0;
    *kind = SULFUR_AUDIO_OPUS_CONCEALED;
    if (current && packet->arrival_ns <= presentation_ns) {
        decoded = opus_decode_float(receiver->codec, packet->data, (opus_int32)packet->size,
                                    receiver->samples, frames, 0);
        if (decoded == frames) {
            *kind = SULFUR_AUDIO_OPUS_RECEIVED;
        }
    }
    if (decoded != frames) {
        uint64_t next_frame = frame + (uint64_t)frames;
        const remote_opus_packet *next = packet_slot(receiver, next_frame);
        if (next->size != 0U && next->media_frame == next_frame && next->arrival_ns <= presentation_ns &&
            opus_packet_has_lbrr(next->data, (opus_int32)next->size) == 1) {
            decoded = opus_decode_float(receiver->codec, next->data, (opus_int32)next->size,
                                        receiver->samples, frames, 1);
            if (decoded == frames) {
                *kind = SULFUR_AUDIO_OPUS_RECOVERED;
            }
        }
        if (decoded != frames) {
            decoded = opus_decode_float(receiver->codec, NULL, 0, receiver->samples, frames, 0);
        }
    }
    if (decoded != frames) {
        return decoded < 0 ? remote_opus_status(decoded) : SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (*kind == SULFUR_AUDIO_OPUS_RECEIVED && receiver->desc.positional) {
        sulfur_audio_sound_spatial spatial;
        sulfur_audio_sound_get_spatial(receiver->sound, &spatial);
        spatial.position[0] = packet->position.x;
        spatial.position[1] = packet->position.y;
        spatial.position[2] = packet->position.z;
        sulfur_audio_sound_set_spatial(receiver->sound, &spatial);
    }
    if (current) {
        packet->size = 0U;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status receiver_playout(sulfur_audio_opus_receiver *receiver, uint64_t presentation_ns,
    uint64_t audio_frame, float rate, sulfur_audio_opus_playout *playout, size_t *output_frames)
{
    if (receiver == NULL || playout == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t space;
    sulfur_audio_source_stream_writable(receiver->source, &space);
    uint32_t frames = receiver->desc.packet_frames;
    const bool clocked = output_frames != NULL;
    const size_t capacity = clocked ? frames + (REMOTE_CLOCKED_FRAMES - REMOTE_MAX_FRAMES) : frames;
    if (clocked) {
        *output_frames = 0;
    }
    if (!receiver->buffered || presentation_ns < receiver->first_arrival_ns + receiver->delay_ns || space < capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_audio_sound_status sound_status;
    sulfur_audio_sound_get_status(receiver->sound, &sound_status);
    if (audio_frame > UINT64_MAX - capacity || receiver->media_frame > UINT64_MAX - frames ||
        audio_frame < sound_status.frame || (receiver->anchored && audio_frame != receiver->next_audio_frame)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (receiver->anchored && receiver->clocked != clocked) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (clocked && receiver->resampler == NULL) {
        float *samples = malloc(capacity * receiver->format.channel_count * sizeof(*samples));
        if (samples == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        sulfur_status status = sulfur_audio_resampler_create(&receiver->format, OPUS_RATE, &receiver->resampler);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(samples);
            return status;
        }
        receiver->clocked_samples = samples;
    }
    if (!receiver->playing) {
        sulfur_status status = sulfur_audio_sound_start(receiver->sound, audio_frame);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        receiver->playing = true;
    }
    sulfur_audio_opus_playout_kind kind;
    sulfur_status status = decode_remote_packet(receiver, presentation_ns, &kind);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_audio_buffer_view block = {.format = receiver->format, .frames = frames, .planes = {receiver->samples}};
    if (clocked) {
        sulfur_audio_buffer_view output = {.format = receiver->format, .frames = capacity, .planes = {receiver->clocked_samples}};
        status = sulfur_audio_resampler_set_pitch(receiver->resampler, rate);
        size_t consumed, produced;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_audio_resampler_process(receiver->resampler, &block, &consumed, &output, &produced);
        }
        if (status != SULFUR_STATUS_SUCCESS || consumed != frames || produced == 0) {
            return status != SULFUR_STATUS_SUCCESS ? status : SULFUR_STATUS_TRANSFER_FAILED;
        }
        block = output;
        block.frames = produced;
    }
    size_t written;
    status = sulfur_audio_source_stream_write(receiver->source, &block, &written);
    if (status != SULFUR_STATUS_SUCCESS || written != block.frames) {
        return status != SULFUR_STATUS_SUCCESS ? status : SULFUR_STATUS_TRANSFER_FAILED;
    }
    *playout = (sulfur_audio_opus_playout){receiver->media_frame, kind};
    receiver->media_frame += frames;
    receiver->next_audio_frame = audio_frame + written;
    receiver->anchored = true;
    receiver->clocked = clocked;
    if (clocked) {
        *output_frames = written;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_opus_receiver_playout(sulfur_audio_opus_receiver *receiver, uint64_t presentation_ns,
                                                 uint64_t audio_frame, sulfur_audio_opus_playout *playout)
{
    return receiver_playout(receiver, presentation_ns, audio_frame, 1.0f, playout, NULL);
}

sulfur_status sulfur_audio_opus_receiver_playout_rate(sulfur_audio_opus_receiver *receiver, uint64_t presentation_ns,
    uint64_t audio_frame, float rate, sulfur_audio_opus_playout *playout, size_t *output_frames)
{
    if (output_frames == NULL || !(rate >= 0.995f && rate <= 1.005f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return receiver_playout(receiver, presentation_ns, audio_frame, rate, playout, output_frames);
}

sulfur_status sulfur_audio_opus_receiver_reset(sulfur_audio_opus_receiver *receiver)
{
    if (receiver == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = remote_opus_status(opus_decoder_ctl(receiver->codec, OPUS_RESET_STATE));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_source_stream_clear(receiver->source);
        if (receiver->resampler != NULL) {
            sulfur_audio_resampler_reset(receiver->resampler);
        }
        memset(receiver->packets, 0, sizeof(receiver->packets));
        receiver->anchored = false;
        receiver->buffered = false;
        receiver->playing = false;
    }
    return status;
}

struct sulfur_audio_opus_packet_encoder {
    ogg_opus_encoder *codec;
    sulfur_audio_format format;
    sulfur_audio_opus_packet_function write;
    void *user;
    unsigned char header[21 + SULFUR_AUDIO_MAX_CHANNELS];
    size_t header_size;
    uint64_t input_frames, encoded_frames, final_sample;
    uint32_t pre_skip;
    bool draining, finished;
};

struct sulfur_audio_opus_packet_decoder {
    OpusMSDecoder *codec;
    sulfur_audio_format format;
    uint32_t pre_skip, remaining_skip;
    float samples[];
};

static void emit_opus_packet(void *user, const unsigned char *data, opus_int32 size, opus_uint32 flags)
{
    (void)flags;
    sulfur_audio_opus_packet_encoder *encoder = user;
    if (encoder->codec->status != SULFUR_STATUS_SUCCESS) {
        return;
    }
    if (!encoder->header_size) {
        OpusHead head;
        if (size < 19 || (size_t)size > sizeof(encoder->header) || opus_head_parse(&head, data, (size_t)size) != 0) {
            encoder->codec->status = SULFUR_STATUS_INVALID_PROGRAM;
            return;
        }
        memcpy(encoder->header, data, (size_t)size);
        encoder->header_size = (size_t)size;
        encoder->pre_skip = head.pre_skip;
        return;
    }
    if (size >= 8 && memcmp(data, "OpusTags", 8) == 0) {
        return;
    }
    int samples = opus_packet_get_nb_samples(data, size, OPUS_RATE);
    if (samples <= 0 || (uint64_t)samples > UINT64_MAX - encoder->encoded_frames) {
        encoder->codec->status = SULFUR_STATUS_INVALID_PROGRAM;
        return;
    }
    const uint64_t end = encoder->encoded_frames + (uint32_t)samples;
    const uint64_t trim = encoder->draining && end > encoder->final_sample ? end - encoder->final_sample : 0;
    if (trim > (uint32_t)samples) {
        encoder->codec->status = SULFUR_STATUS_INVALID_PROGRAM;
        return;
    }
    const sulfur_audio_opus_packet packet = {
        .data = data, .size = (size_t)size, .first_sample = encoder->encoded_frames,
        .samples = (uint32_t)samples, .end_trim = (uint32_t)trim,
    };
    encoder->codec->status = encoder->write(&packet, encoder->user);
    encoder->encoded_frames = end;
}

sulfur_status sulfur_audio_opus_packet_encoder_create(const sulfur_audio_format *format,
    const sulfur_audio_encoder_options *options, sulfur_audio_opus_packet_function write, void *user,
    sulfur_audio_opus_packet_encoder **encoder)
{
    if (!encoder || !write || sulfur_audio_format_validate(format) != SULFUR_STATUS_SUCCESS ||
        format->sample_rate > INT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *encoder = NULL;
    sulfur_audio_opus_packet_encoder *created = calloc(1, sizeof(*created));
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const sulfur_audio_encoder_options defaults = {0};
    void *state = NULL;
    sulfur_status status = ogg_opus_begin_encode(format, options ? options : &defaults, NULL, &state);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    created->codec = state;
    created->format = *format;
    created->write = write;
    created->user = user;
    created->codec->discard_pages = true;
    if (ope_encoder_ctl(created->codec->encoder, OPE_SET_DECISION_DELAY(0)) != OPE_OK ||
        ope_encoder_ctl(created->codec->encoder, OPE_SET_PACKET_CALLBACK(emit_opus_packet, created)) != OPE_OK ||
        ope_encoder_flush_header(created->codec->encoder) != OPE_OK || !created->header_size) {
        status = created->codec->status == SULFUR_STATUS_SUCCESS ?
            SULFUR_STATUS_INITIALIZATION_FAILED : created->codec->status;
        sulfur_audio_opus_packet_encoder_destroy(created);
        return status;
    }
    *encoder = created;
    return SULFUR_STATUS_SUCCESS;
}

const void *sulfur_audio_opus_packet_encoder_header(const sulfur_audio_opus_packet_encoder *encoder,
    size_t *size, uint32_t *pre_skip)
{
    if (!encoder || !size || !pre_skip) {
        return NULL;
    }
    *size = encoder->header_size;
    *pre_skip = encoder->pre_skip;
    return encoder->header;
}

sulfur_status sulfur_audio_opus_packet_encoder_write(sulfur_audio_opus_packet_encoder *encoder,
    const sulfur_audio_buffer_view *source)
{
    if (!encoder || !source || encoder->draining || !sulfur_audio_format_equal(&source->format, &encoder->format) ||
        source->frames > (uint64_t)(INT64_MAX - INT32_MAX) / OPUS_RATE - encoder->input_frames) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = ogg_opus_encode(encoder->codec, source, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        encoder->input_frames += source->frames;
    } else {
        encoder->codec->status = status;
    }
    return status;
}

sulfur_status sulfur_audio_opus_packet_encoder_drain(sulfur_audio_opus_packet_encoder *encoder)
{
    if (!encoder) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (encoder->finished || encoder->codec->status != SULFUR_STATUS_SUCCESS) {
        return encoder->codec->status;
    }
    encoder->draining = true;
    encoder->final_sample = (encoder->input_frames * OPUS_RATE + encoder->format.sample_rate - 1) /
        encoder->format.sample_rate + encoder->pre_skip;
    encoder->codec->status = ogg_opus_finish_encode(encoder->codec, NULL);
    encoder->finished = true;
    return encoder->codec->status;
}

void sulfur_audio_opus_packet_encoder_destroy(sulfur_audio_opus_packet_encoder *encoder)
{
    if (encoder) {
        ogg_opus_end_encode(encoder->codec);
        free(encoder);
    }
}

sulfur_status sulfur_audio_opus_packet_decoder_create(const void *header, size_t size,
    sulfur_audio_opus_packet_decoder **decoder)
{
    if (!header || !size || !decoder) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *decoder = NULL;
    OpusHead head;
    int parsed = opus_head_parse(&head, header, size);
    if (parsed != 0) {
        return parsed == OP_EIMPL || parsed == OP_EVERSION ? SULFUR_STATUS_UNSUPPORTED : SULFUR_STATUS_INVALID_PROGRAM;
    }
    sulfur_audio_format format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32, .layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = OPUS_RATE, .channel_count = (uint32_t)head.channel_count};
    if (!audio_codec_vorbis_channels(format.channel_count, format.channels)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_audio_opus_packet_decoder *created = calloc(1, sizeof(*created) +
        sizeof(float) * format.channel_count * OPUS_DECODE_FRAMES);
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    int error;
    created->codec = opus_multistream_decoder_create(OPUS_RATE, head.channel_count, head.stream_count,
        head.coupled_count, head.mapping, &error);
    if (error == OPUS_OK) {
        error = opus_multistream_decoder_ctl(created->codec, OPUS_SET_GAIN(head.output_gain));
    }
    if (error != OPUS_OK) {
        sulfur_audio_opus_packet_decoder_destroy(created);
        return remote_opus_status(error);
    }
    created->format = format;
    created->pre_skip = head.pre_skip;
    created->remaining_skip = head.pre_skip;
    *decoder = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_opus_packet_decoder_read(sulfur_audio_opus_packet_decoder *decoder,
    const void *data, size_t size, uint32_t end_trim, sulfur_audio_buffer_view *view,
    uint32_t *decoded_samples, uint32_t *pre_skipped_samples)
{
    if (!decoder || !data || !size || size > INT32_MAX || !view) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *view = (sulfur_audio_buffer_view){0};
    const int samples = opus_packet_get_nb_samples(data, (opus_int32)size, OPUS_RATE);
    if (samples <= 0 || end_trim > (uint32_t)samples) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const int decoded = opus_multistream_decode_float(decoder->codec, data, (opus_int32)size,
        decoder->samples, OPUS_DECODE_FRAMES, 0);
    if (decoded < 0) {
        return remote_opus_status(decoded);
    }
    if (decoded != samples) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    const uint32_t skip = decoder->remaining_skip < (uint32_t)decoded ? decoder->remaining_skip : (uint32_t)decoded;
    decoder->remaining_skip -= skip;
    const uint32_t usable = (uint32_t)decoded - skip;
    if (decoded_samples) {
        *decoded_samples = (uint32_t)decoded;
    }
    if (pre_skipped_samples) {
        *pre_skipped_samples = skip;
    }
    *view = (sulfur_audio_buffer_view){.format = decoder->format,
        .planes = {decoder->samples + (size_t)skip * decoder->format.channel_count},
        .frames = usable > end_trim ? usable - end_trim : 0};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_opus_packet_decoder_reset(sulfur_audio_opus_packet_decoder *decoder, bool from_start)
{
    if (!decoder) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const int error = opus_multistream_decoder_ctl(decoder->codec, OPUS_RESET_STATE);
    if (error == OPUS_OK) {
        decoder->remaining_skip = from_start ? decoder->pre_skip : 0;
    }
    return remote_opus_status(error);
}

void sulfur_audio_opus_packet_decoder_destroy(sulfur_audio_opus_packet_decoder *decoder)
{
    if (decoder) {
        opus_multistream_decoder_destroy(decoder->codec);
        free(decoder);
    }
}
