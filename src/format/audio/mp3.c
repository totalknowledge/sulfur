#include "codec_internal.h"

#include <sulfur/format/audio/mp3.h>

#include <minimp3_ex.h>

#include <stdlib.h>
#include <string.h>

enum { MP3_DETECT_BYTES = 64 * 1024, MP3_HEADER_SIZE = 4 };

typedef struct mp3_decoder {
    mp3dec_ex_t stream;
    sulfur_audio_format format;
} mp3_decoder;

static bool frame_header(const unsigned char *data, size_t size)
{
    if (size < MP3_HEADER_SIZE || data[0] != 0xFFU || (data[1] & 0xE0U) != 0xE0U) {
        return false;
    }
    unsigned version = (data[1] >> 3U) & 3U;
    unsigned layer = (data[1] >> 1U) & 3U;
    unsigned bitrate = data[2] >> 4U;
    unsigned rate = (data[2] >> 2U) & 3U;
    return version != 1U && layer != 0U && bitrate != 15U && rate != 3U;
}

static bool mp3_recognize(const unsigned char *data, size_t size)
{
    if (!(size >= 3U && memcmp(data, "ID3", 3) == 0) && !frame_header(data, size)) {
        return false;
    }
    return mp3dec_detect_buf(data, size < MP3_DETECT_BYTES ? size : MP3_DETECT_BYTES) == 0;
}

static sulfur_status mp3_open(const unsigned char *data, size_t size, sulfur_audio_format *format,
                              uint64_t *frame_count, void **state)
{
    mp3_decoder *decoder = calloc(1, sizeof(*decoder));
    if (decoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    int result = mp3dec_ex_open_buf(&decoder->stream, data, size, MP3D_SEEK_TO_SAMPLE);
    if (result != 0 || decoder->stream.info.channels <= 0 || decoder->stream.info.channels > 2 ||
        decoder->stream.info.hz <= 0) {
        if (result == 0) {
            mp3dec_ex_close(&decoder->stream);
        }
        free(decoder);
        return result == MP3D_E_MEMORY ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    decoder->format = (sulfur_audio_format){
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = (uint32_t)decoder->stream.info.hz,
        .channel_count = (uint32_t)decoder->stream.info.channels,
    };
    audio_codec_vorbis_channels(decoder->format.channel_count, decoder->format.channels);
    *format = decoder->format;
    *frame_count = decoder->stream.samples / decoder->format.channel_count;
    *state = decoder;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status mp3_decode(void *state, size_t frames, sulfur_audio_buffer_view *decoded)
{
    mp3_decoder *decoder = state;
    *decoded = (sulfur_audio_buffer_view){.format = decoder->format};
    mp3d_sample_t *samples = NULL;
    mp3dec_frame_info_t info;
    size_t count = mp3dec_ex_read_frame(&decoder->stream, &samples, &info, frames * decoder->format.channel_count);
    if (count == 0U) {
        return decoder->stream.last_error == 0 || decoder->stream.last_error == MP3D_E_DECODE
                   ? SULFUR_STATUS_SUCCESS
                   : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    decoded->planes[0] = samples;
    decoded->frames = count / decoder->format.channel_count;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status mp3_seek(void *state, uint64_t frame)
{
    mp3_decoder *decoder = state;
    uint64_t sample = frame * decoder->format.channel_count;
    if (sample > decoder->stream.samples) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return mp3dec_ex_seek(&decoder->stream, sample) == 0 ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

static void mp3_close(void *state)
{
    mp3_decoder *decoder = state;
    mp3dec_ex_close(&decoder->stream);
    free(decoder);
}

static const sulfur_audio_codec mp3_codec = {
    .recognize = mp3_recognize,
    .open = mp3_open,
    .decode = mp3_decode,
    .seek = mp3_seek,
    .close = mp3_close,
};

const sulfur_audio_codec *sulfur_audio_mp3_codec(void)
{
    return &mp3_codec;
}
