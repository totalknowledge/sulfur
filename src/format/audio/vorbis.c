#include "codec_internal.h"

#include <sulfur/format/audio/vorbis.h>

#include <ogg/ogg.h>
#include <vorbis/codec.h>
#include <vorbis/vorbisenc.h>
#include <vorbis/vorbisfile.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { VORBIS_SERIAL = 0x53554C46, VORBIS_DECODE_FRAMES = 4096 };

static const float default_quality = 0.45f;

typedef struct memory_source {
    const unsigned char *data;
    size_t size;
    size_t position;
} memory_source;

typedef struct vorbis_decoder {
    memory_source source;
    OggVorbis_File file;
    sulfur_audio_format format;
    long sample_rate;
    int channels;
} vorbis_decoder;

typedef struct vorbis_encoder {
    vorbis_info info;
    vorbis_comment comment;
    vorbis_dsp_state dsp;
    vorbis_block block;
    ogg_stream_state stream;
    uint32_t positions[SULFUR_AUDIO_MAX_CHANNELS];
    bool stream_ready;
    bool dsp_ready;
} vorbis_encoder;

static size_t memory_read(void *destination, size_t size, size_t count, void *user)
{
    memory_source *source = user;
    size_t available = source->size - source->position;
    size_t wanted = size == 0U ? 0U : count * size;
    size_t bytes = wanted < available ? wanted : available;
    memcpy(destination, source->data + source->position, bytes);
    source->position += bytes;
    return size == 0U ? 0U : bytes / size;
}

static int memory_seek(void *user, ogg_int64_t offset, int whence)
{
    memory_source *source = user;
    ogg_int64_t base = whence == SEEK_CUR ? (ogg_int64_t)source->position
                       : whence == SEEK_END ? (ogg_int64_t)source->size
                                            : 0;
    ogg_int64_t target = base + offset;
    if (target < 0 || target > (ogg_int64_t)source->size) {
        return -1;
    }
    source->position = (size_t)target;
    return 0;
}

static long memory_tell(void *user)
{
    return (long)((memory_source *)user)->position;
}

static bool vorbis_recognize(const unsigned char *data, size_t size)
{
    const unsigned char *packet = NULL;
    size_t packet_size = 0U;
    return audio_codec_ogg_first_packet(data, size, &packet, &packet_size) && packet_size >= 7U &&
           memcmp(packet, "\x01vorbis", 7) == 0;
}

static sulfur_status vorbis_open(const unsigned char *data, size_t size, sulfur_audio_format *format,
                                 uint64_t *frame_count, void **state)
{
    vorbis_decoder *decoder = calloc(1, sizeof(*decoder));
    if (decoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    decoder->source = (memory_source){.data = data, .size = size};
    const ov_callbacks callbacks = {
        .read_func = memory_read,
        .seek_func = memory_seek,
        .close_func = NULL,
        .tell_func = memory_tell,
    };
    if (ov_open_callbacks(&decoder->source, &decoder->file, NULL, 0, callbacks) != 0) {
        free(decoder);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const vorbis_info *info = ov_info(&decoder->file, -1);
    if (info == NULL || info->channels <= 0 || info->channels > SULFUR_AUDIO_MAX_CHANNELS || info->rate <= 0) {
        ov_clear(&decoder->file);
        free(decoder);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    decoder->sample_rate = info->rate;
    decoder->channels = info->channels;
    decoder->format = (sulfur_audio_format){
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_PLANAR,
        .sample_rate = (uint32_t)info->rate,
        .channel_count = (uint32_t)info->channels,
    };
    audio_codec_vorbis_channels(decoder->format.channel_count, decoder->format.channels);
    ogg_int64_t total = ov_pcm_total(&decoder->file, -1);
    *format = decoder->format;
    *frame_count = total < 0 ? SULFUR_AUDIO_UNKNOWN_FRAME_COUNT : (uint64_t)total;
    *state = decoder;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status vorbis_decode(void *state, size_t frames, sulfur_audio_buffer_view *decoded)
{
    vorbis_decoder *decoder = state;
    *decoded = (sulfur_audio_buffer_view){.format = decoder->format};
    int wanted = frames < VORBIS_DECODE_FRAMES ? (int)frames : VORBIS_DECODE_FRAMES;
    for (;;) {
        float **pcm = NULL;
        int section = 0;
        long count = ov_read_float(&decoder->file, &pcm, wanted, &section);
        if (count == OV_HOLE) {
            continue;
        }
        if (count < 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const vorbis_info *info = ov_info(&decoder->file, section);
        if (count == 0 || info == NULL || info->channels != decoder->channels || info->rate != decoder->sample_rate) {
            return SULFUR_STATUS_SUCCESS;
        }
        for (int channel = 0; channel < decoder->channels; channel++) {
            decoded->planes[channel] = pcm[channel];
        }
        decoded->frames = (size_t)count;
        return SULFUR_STATUS_SUCCESS;
    }
}

static sulfur_status vorbis_seek(void *state, uint64_t frame)
{
    vorbis_decoder *decoder = state;
    ogg_int64_t total = ov_pcm_total(&decoder->file, -1);
    if (total >= 0 && frame > (uint64_t)total) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return ov_pcm_seek(&decoder->file, (ogg_int64_t)frame) == 0 ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

static void vorbis_close(void *state)
{
    vorbis_decoder *decoder = state;
    ov_clear(&decoder->file);
    free(decoder);
}

static sulfur_status write_pages(vorbis_encoder *encoder, audio_codec_output *output, bool flush)
{
    ogg_page page;
    while (flush ? ogg_stream_flush(&encoder->stream, &page) != 0 : ogg_stream_pageout(&encoder->stream, &page) != 0) {
        sulfur_status status = audio_codec_output_append(output, page.header, (size_t)page.header_len);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = audio_codec_output_append(output, page.body, (size_t)page.body_len);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status drain(vorbis_encoder *encoder, audio_codec_output *output)
{
    while (vorbis_analysis_blockout(&encoder->dsp, &encoder->block) == 1) {
        if (vorbis_analysis(&encoder->block, NULL) != 0 || vorbis_bitrate_addblock(&encoder->block) != 0) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        ogg_packet packet;
        while (vorbis_bitrate_flushpacket(&encoder->dsp, &packet) == 1) {
            ogg_stream_packetin(&encoder->stream, &packet);
            sulfur_status status = write_pages(encoder, output, false);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void vorbis_end_encode(void *state)
{
    vorbis_encoder *encoder = state;
    if (encoder == NULL) {
        return;
    }
    if (encoder->stream_ready) {
        ogg_stream_clear(&encoder->stream);
    }
    if (encoder->dsp_ready) {
        vorbis_block_clear(&encoder->block);
        vorbis_dsp_clear(&encoder->dsp);
    }
    vorbis_comment_clear(&encoder->comment);
    vorbis_info_clear(&encoder->info);
    free(encoder);
}

static sulfur_status vorbis_begin_encode(const sulfur_audio_format *format,
                                         const sulfur_audio_encoder_options *options, audio_codec_output *output,
                                         void **state)
{
    sulfur_audio_channel order[SULFUR_AUDIO_MAX_CHANNELS];
    vorbis_encoder *encoder = calloc(1, sizeof(*encoder));
    if (encoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (audio_codec_vorbis_channels(format->channel_count, order)) {
        if (!audio_codec_channel_positions(format, order, encoder->positions)) {
            free(encoder);
            return SULFUR_STATUS_UNSUPPORTED;
        }
    } else {
        for (uint32_t channel = 0U; channel < format->channel_count; channel++) {
            encoder->positions[channel] = channel;
        }
    }
    vorbis_info_init(&encoder->info);
    vorbis_comment_init(&encoder->comment);
    int result = options->bitrate != 0U
                     ? vorbis_encode_init(&encoder->info, (long)format->channel_count, (long)format->sample_rate, -1,
                                          (long)options->bitrate, -1)
                     : vorbis_encode_init_vbr(&encoder->info, (long)format->channel_count,
                                              (long)format->sample_rate,
                                              -0.1f + 1.1f * audio_codec_quality(options, default_quality));
    if (result != 0 || vorbis_analysis_init(&encoder->dsp, &encoder->info) != 0) {
        vorbis_end_encode(encoder);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    vorbis_block_init(&encoder->dsp, &encoder->block);
    encoder->dsp_ready = true;
    ogg_stream_init(&encoder->stream, VORBIS_SERIAL);
    encoder->stream_ready = true;
    ogg_packet identification;
    ogg_packet comments;
    ogg_packet codebooks;
    vorbis_analysis_headerout(&encoder->dsp, &encoder->comment, &identification, &comments, &codebooks);
    ogg_stream_packetin(&encoder->stream, &identification);
    ogg_stream_packetin(&encoder->stream, &comments);
    ogg_stream_packetin(&encoder->stream, &codebooks);
    sulfur_status status = write_pages(encoder, output, true);
    if (status != SULFUR_STATUS_SUCCESS) {
        vorbis_end_encode(encoder);
        return status;
    }
    *state = encoder;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status vorbis_encode(void *state, const sulfur_audio_buffer_view *source, audio_codec_output *output)
{
    vorbis_encoder *encoder = state;
    if (source->frames == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (source->frames > INT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    float **buffer = vorbis_analysis_buffer(&encoder->dsp, (int)source->frames);
    sulfur_audio_buffer_view destination = {.format = source->format, .frames = source->frames};
    destination.format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    destination.format.layout = SULFUR_AUDIO_PLANAR;
    for (uint32_t channel = 0U; channel < source->format.channel_count; channel++) {
        destination.planes[channel] = buffer[encoder->positions[channel]];
    }
    sulfur_status status = sulfur_audio_buffer_view_convert(source, &destination);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    vorbis_analysis_wrote(&encoder->dsp, (int)source->frames);
    return drain(encoder, output);
}

static sulfur_status vorbis_finish_encode(void *state, audio_codec_output *output)
{
    vorbis_encoder *encoder = state;
    vorbis_analysis_wrote(&encoder->dsp, 0);
    sulfur_status status = drain(encoder, output);
    return status == SULFUR_STATUS_SUCCESS ? write_pages(encoder, output, true) : status;
}

static const sulfur_audio_codec vorbis_codec = {
    .recognize = vorbis_recognize,
    .open = vorbis_open,
    .decode = vorbis_decode,
    .seek = vorbis_seek,
    .close = vorbis_close,
    .begin_encode = vorbis_begin_encode,
    .encode = vorbis_encode,
    .finish_encode = vorbis_finish_encode,
    .end_encode = vorbis_end_encode,
};

const sulfur_audio_codec *sulfur_audio_vorbis_codec(void)
{
    return &vorbis_codec;
}
