#include "codec_internal.h"

#include <sulfur/format/audio/opus.h>

#include <opusenc.h>
#include <opusfile.h>

#include <stdlib.h>
#include <string.h>

enum {
    OPUS_RATE = 48000,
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
    if (encoder->status == SULFUR_STATUS_SUCCESS) {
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
