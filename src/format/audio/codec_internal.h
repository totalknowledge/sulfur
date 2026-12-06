#ifndef SULFUR_FORMAT_AUDIO_CODEC_INTERNAL_H
#define SULFUR_FORMAT_AUDIO_CODEC_INTERNAL_H

#include <sulfur/format/audio/codec.h>

typedef struct audio_codec_output {
    unsigned char *bytes;
    size_t size;
    size_t capacity;
} audio_codec_output;

sulfur_status audio_codec_output_append(audio_codec_output *output, const void *bytes, size_t size);

bool audio_codec_ogg_first_packet(const unsigned char *data, size_t size, const unsigned char **packet,
                                  size_t *packet_size);
bool audio_codec_vorbis_channels(uint32_t count, sulfur_audio_channel *channels);
bool audio_codec_channel_positions(const sulfur_audio_format *format, const sulfur_audio_channel *order,
                                   uint32_t *positions);
float audio_codec_quality(const sulfur_audio_encoder_options *options, float fallback);

void audio_decoder_own_source(sulfur_audio_decoder *decoder, const void *data,
    void (*release)(const void *, void *), void *user);

struct sulfur_audio_codec {
    bool (*recognize)(const unsigned char *data, size_t size);
    sulfur_status (*open)(const unsigned char *data, size_t size, sulfur_audio_format *format,
                          uint64_t *frame_count, void **state);
    sulfur_status (*decode)(void *state, size_t frames, sulfur_audio_buffer_view *decoded);
    sulfur_status (*seek)(void *state, uint64_t frame);
    void (*close)(void *state);
    sulfur_status (*begin_encode)(const sulfur_audio_format *format, const sulfur_audio_encoder_options *options,
                                  audio_codec_output *output, void **state);
    sulfur_status (*encode)(void *state, const sulfur_audio_buffer_view *source, audio_codec_output *output);
    sulfur_status (*finish_encode)(void *state, audio_codec_output *output);
    void (*end_encode)(void *state);
};

#endif
