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

/* format is the sample data the source stores. frame_count is
 * SULFUR_AUDIO_UNKNOWN_FRAME_COUNT when the source does not say. */
typedef struct sulfur_audio_decoder_info {
    const sulfur_audio_codec *codec;
    sulfur_audio_format format;
    uint64_t frame_count;
} sulfur_audio_decoder_info;

/* Codec descriptors are immutable. A decoder borrows data until it is
 * destroyed and uses the first codec that recognizes it. Data no codec
 * recognizes returns SULFUR_STATUS_UNSUPPORTED; recognized but malformed or
 * unsupported data returns the codec's status. */
sulfur_status sulfur_audio_decoder_open(const sulfur_audio_codec *const *codecs, size_t codec_count,
                                        const void *data, size_t size, sulfur_audio_decoder **decoder);
void sulfur_audio_decoder_destroy(sulfur_audio_decoder *decoder);
sulfur_status sulfur_audio_decoder_get_info(const sulfur_audio_decoder *decoder, sulfur_audio_decoder_info *info);

/* Decodes the next frames into destination, which needs the source's sample
 * rate and channel positions and may use any sample type and layout. Fewer
 * frames than requested means the end was reached. */
sulfur_status sulfur_audio_decoder_read(sulfur_audio_decoder *decoder, const sulfur_audio_buffer_view *destination,
                                        size_t *frames_read);
sulfur_status sulfur_audio_decoder_seek(sulfur_audio_decoder *decoder, uint64_t frame);

/* Decodes from the current frame to the end into a new shared resource in
 * format, or in the stored format when format is NULL. format needs the
 * stored sample rate and channel positions. No remaining frames returns
 * SULFUR_STATUS_INVALID_RANGE. */
sulfur_status sulfur_audio_decoder_create_resource(sulfur_audio_decoder *decoder, const sulfur_audio_format *format,
                                                   sulfur_audio_resource **resource);

/* An encoder stores samples in format, which the codec must support. Writes
 * convert the source's sample type and layout. finish completes the encoded
 * bytes, which stay borrowed until the encoder is destroyed; writes after
 * finish return SULFUR_STATUS_INVALID_ARGUMENT. */
sulfur_status sulfur_audio_encoder_create(const sulfur_audio_codec *codec, const sulfur_audio_format *format,
                                          sulfur_audio_encoder **encoder);
void sulfur_audio_encoder_destroy(sulfur_audio_encoder *encoder);
sulfur_status sulfur_audio_encoder_write(sulfur_audio_encoder *encoder, const sulfur_audio_buffer_view *source);
sulfur_status sulfur_audio_encoder_finish(sulfur_audio_encoder *encoder, const void **data, size_t *size);

#ifdef __cplusplus
}
#endif

#endif
