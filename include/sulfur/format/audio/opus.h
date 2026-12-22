#ifndef SULFUR_FORMAT_AUDIO_OPUS_H
#define SULFUR_FORMAT_AUDIO_OPUS_H

#include <sulfur/format/audio/codec.h>

#ifdef __cplusplus
extern "C" {
#endif

const sulfur_audio_codec *sulfur_audio_opus_codec(void);

enum {
    SULFUR_AUDIO_OPUS_SAMPLE_RATE = 48000,
    SULFUR_AUDIO_OPUS_MAX_DATAGRAM_SIZE = 1200,
    SULFUR_AUDIO_OPUS_JITTER_CAPACITY = 64,
};

typedef struct sulfur_audio_opus_packet_encoder sulfur_audio_opus_packet_encoder;
typedef struct sulfur_audio_opus_packet_decoder sulfur_audio_opus_packet_decoder;

typedef struct sulfur_audio_opus_packet {
    const void *data;
    size_t size;
    uint64_t first_sample;
    uint32_t samples, end_trim;
} sulfur_audio_opus_packet;

typedef sulfur_status (*sulfur_audio_opus_packet_function)(const sulfur_audio_opus_packet *packet, void *user);

sulfur_status sulfur_audio_opus_packet_encoder_create(const sulfur_audio_format *format,
    const sulfur_audio_encoder_options *options, sulfur_audio_opus_packet_function write, void *user,
    sulfur_audio_opus_packet_encoder **encoder);
const void *sulfur_audio_opus_packet_encoder_header(const sulfur_audio_opus_packet_encoder *encoder,
    size_t *size, uint32_t *pre_skip);
sulfur_status sulfur_audio_opus_packet_encoder_write(sulfur_audio_opus_packet_encoder *encoder,
    const sulfur_audio_buffer_view *source);
sulfur_status sulfur_audio_opus_packet_encoder_drain(sulfur_audio_opus_packet_encoder *encoder);
void sulfur_audio_opus_packet_encoder_destroy(sulfur_audio_opus_packet_encoder *encoder);

sulfur_status sulfur_audio_opus_packet_decoder_create(const void *header, size_t size,
    sulfur_audio_opus_packet_decoder **decoder);
sulfur_status sulfur_audio_opus_packet_decoder_read(sulfur_audio_opus_packet_decoder *decoder,
    const void *data, size_t size, uint32_t end_trim, sulfur_audio_buffer_view *view,
    uint32_t *decoded_samples, uint32_t *pre_skipped_samples);
sulfur_status sulfur_audio_opus_packet_decoder_reset(sulfur_audio_opus_packet_decoder *decoder, bool from_start);
void sulfur_audio_opus_packet_decoder_destroy(sulfur_audio_opus_packet_decoder *decoder);

typedef struct sulfur_audio_opus_stream_description {
    uint32_t stream_id;
    uint32_t channel_count;
    uint32_t packet_frames;
    bool positional;
} sulfur_audio_opus_stream_description;

typedef struct sulfur_audio_opus_sender_options {
    uint32_t bitrate;
    uint32_t expected_loss_percent;
    bool voice;
} sulfur_audio_opus_sender_options;

typedef enum sulfur_audio_opus_playout_kind {
    SULFUR_AUDIO_OPUS_RECEIVED,
    SULFUR_AUDIO_OPUS_RECOVERED,
    SULFUR_AUDIO_OPUS_CONCEALED,
} sulfur_audio_opus_playout_kind;

typedef struct sulfur_audio_opus_playout {
    uint64_t media_frame;
    sulfur_audio_opus_playout_kind kind;
} sulfur_audio_opus_playout;

typedef struct sulfur_audio_opus_sender sulfur_audio_opus_sender;
typedef struct sulfur_audio_opus_receiver sulfur_audio_opus_receiver;

sulfur_status sulfur_audio_opus_stream_validate(const sulfur_audio_opus_stream_description *desc, bool voice);

sulfur_status sulfur_audio_opus_sender_create(const sulfur_audio_opus_stream_description *desc,
                                               const sulfur_audio_opus_sender_options *options,
                                               sulfur_audio_opus_sender **sender);
void sulfur_audio_opus_sender_destroy(sulfur_audio_opus_sender *sender);
sulfur_status sulfur_audio_opus_sender_get_latency(const sulfur_audio_opus_sender *sender, uint32_t *frames);
sulfur_status sulfur_audio_opus_sender_get_stream(const sulfur_audio_opus_sender *sender,
    sulfur_audio_opus_stream_description *desc, bool *voice);
sulfur_status sulfur_audio_opus_sender_encode(sulfur_audio_opus_sender *sender, uint64_t media_frame,
                                               const sulfur_audio_buffer_view *source, const sulfur_vec3d *position,
                                               void *datagram, size_t capacity, size_t *size);
sulfur_status sulfur_audio_opus_sender_capture(sulfur_audio_opus_sender *sender, sulfur_audio_stream *capture,
                                                uint64_t media_frame, const sulfur_vec3d *position,
                                                void *datagram, size_t capacity, size_t *size);

sulfur_status sulfur_audio_opus_receiver_create(const sulfur_audio_opus_stream_description *desc, uint32_t delay_packets,
                                                 sulfur_audio_opus_receiver **receiver);
void sulfur_audio_opus_receiver_destroy(sulfur_audio_opus_receiver *receiver);
sulfur_audio_element *sulfur_audio_opus_receiver_element(const sulfur_audio_opus_receiver *receiver);
sulfur_status sulfur_audio_opus_receiver_get_stream(const sulfur_audio_opus_receiver *receiver,
    sulfur_audio_opus_stream_description *desc);
sulfur_status sulfur_audio_opus_datagram_stream_id(const void *datagram, size_t size, uint32_t *stream_id);
sulfur_status sulfur_audio_opus_receiver_push(sulfur_audio_opus_receiver *receiver, const void *datagram, size_t size,
                                               uint64_t arrival_nanoseconds);
sulfur_status sulfur_audio_opus_receiver_playout(sulfur_audio_opus_receiver *receiver, uint64_t presentation_nanoseconds,
                                                 uint64_t audio_frame, sulfur_audio_opus_playout *playout);
sulfur_status sulfur_audio_opus_receiver_playout_rate(sulfur_audio_opus_receiver *receiver, uint64_t presentation_nanoseconds,
    uint64_t audio_frame, float rate, sulfur_audio_opus_playout *playout, size_t *output_frames);
sulfur_status sulfur_audio_opus_receiver_reset(sulfur_audio_opus_receiver *receiver);

#ifdef __cplusplus
}
#endif

#endif
