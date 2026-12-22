#ifndef SULFUR_FORMAT_AUDIO_CODEC_H
#define SULFUR_FORMAT_AUDIO_CODEC_H

#include <sulfur/audio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_audio_codec sulfur_audio_codec;
typedef struct sulfur_audio_decoder sulfur_audio_decoder;
typedef struct sulfur_audio_encoder sulfur_audio_encoder;

#define SULFUR_AUDIO_UNKNOWN_FRAME_COUNT UINT64_MAX

typedef struct sulfur_audio_decoder_information {
    const sulfur_audio_codec *codec;
    sulfur_audio_format format;
    uint64_t frame_count;
} sulfur_audio_decoder_information;

sulfur_status sulfur_audio_decoder_open(const sulfur_audio_codec *const *codecs, size_t codec_count,
                                        const void *data, size_t size, sulfur_audio_decoder **decoder);
void sulfur_audio_decoder_destroy(sulfur_audio_decoder *decoder);
sulfur_status sulfur_audio_decoder_get_information(const sulfur_audio_decoder *decoder, sulfur_audio_decoder_information *info);

sulfur_status sulfur_audio_decoder_read(sulfur_audio_decoder *decoder, const sulfur_audio_buffer_view *destination,
                                        size_t *frames_read);
sulfur_status sulfur_audio_decoder_seek(sulfur_audio_decoder *decoder, uint64_t frame);
sulfur_status sulfur_audio_decoder_feed(sulfur_audio_decoder *decoder, sulfur_audio_source *source, bool loop,
                                        size_t *frames_fed);

sulfur_status sulfur_audio_decoder_create_resource_limited(sulfur_audio_decoder *decoder,
    const sulfur_audio_format *format, size_t max_bytes, sulfur_audio_resource **resource);
sulfur_status sulfur_audio_decoder_create_resource(sulfur_audio_decoder *decoder, const sulfur_audio_format *format,
                                                   sulfur_audio_resource **resource);

typedef struct sulfur_audio_encoder_options {
    float quality;
    uint32_t bitrate;
} sulfur_audio_encoder_options;

sulfur_status sulfur_audio_encoder_create(const sulfur_audio_codec *codec, const sulfur_audio_format *format,
                                          sulfur_audio_encoder **encoder);
sulfur_status sulfur_audio_encoder_create_with_options(const sulfur_audio_codec *codec,
                                                       const sulfur_audio_format *format,
                                                       const sulfur_audio_encoder_options *options,
                                                       sulfur_audio_encoder **encoder);
void sulfur_audio_encoder_destroy(sulfur_audio_encoder *encoder);
sulfur_status sulfur_audio_encoder_write(sulfur_audio_encoder *encoder, const sulfur_audio_buffer_view *source);
sulfur_status sulfur_audio_encoder_record(sulfur_audio_encoder *encoder, sulfur_audio_stream *capture,
                                          size_t max_frames, size_t *frames_recorded);
sulfur_status sulfur_audio_encoder_finish(sulfur_audio_encoder *encoder, const void **data, size_t *size);

#ifdef __cplusplus
}
#endif

#endif
