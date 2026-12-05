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

typedef struct sulfur_audio_opus_stream_desc {
    uint32_t stream_id;
    uint32_t channel_count;
    uint32_t packet_frames;
    bool positional;
} sulfur_audio_opus_stream_desc;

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

sulfur_status sulfur_audio_opus_stream_validate(const sulfur_audio_opus_stream_desc *desc, bool voice);

sulfur_status sulfur_audio_opus_sender_create(const sulfur_audio_opus_stream_desc *desc,
                                               const sulfur_audio_opus_sender_options *options,
                                               sulfur_audio_opus_sender **sender);
void sulfur_audio_opus_sender_destroy(sulfur_audio_opus_sender *sender);
sulfur_status sulfur_audio_opus_sender_get_latency(const sulfur_audio_opus_sender *sender, uint32_t *frames);
sulfur_status sulfur_audio_opus_sender_get_stream(const sulfur_audio_opus_sender *sender,
    sulfur_audio_opus_stream_desc *desc, bool *voice);
sulfur_status sulfur_audio_opus_sender_encode(sulfur_audio_opus_sender *sender, uint64_t media_frame,
                                               const sulfur_audio_buffer_view *source, const sulfur_vec3d *position,
                                               void *datagram, size_t capacity, size_t *size);
sulfur_status sulfur_audio_opus_sender_capture(sulfur_audio_opus_sender *sender, sulfur_audio_stream *capture,
                                                uint64_t media_frame, const sulfur_vec3d *position,
                                                void *datagram, size_t capacity, size_t *size);

sulfur_status sulfur_audio_opus_receiver_create(const sulfur_audio_opus_stream_desc *desc, uint32_t delay_packets,
                                                 sulfur_audio_opus_receiver **receiver);
void sulfur_audio_opus_receiver_destroy(sulfur_audio_opus_receiver *receiver);
sulfur_audio_element *sulfur_audio_opus_receiver_element(const sulfur_audio_opus_receiver *receiver);
sulfur_status sulfur_audio_opus_receiver_get_stream(const sulfur_audio_opus_receiver *receiver,
    sulfur_audio_opus_stream_desc *desc);
sulfur_status sulfur_audio_opus_datagram_stream_id(const void *datagram, size_t size, uint32_t *stream_id);
sulfur_status sulfur_audio_opus_receiver_push(sulfur_audio_opus_receiver *receiver, const void *datagram, size_t size,
                                               uint64_t arrival_ns);
sulfur_status sulfur_audio_opus_receiver_playout(sulfur_audio_opus_receiver *receiver, uint64_t presentation_ns,
                                                 uint64_t audio_frame, sulfur_audio_opus_playout *playout);
sulfur_status sulfur_audio_opus_receiver_playout_rate(sulfur_audio_opus_receiver *receiver, uint64_t presentation_ns,
    uint64_t audio_frame, float rate, sulfur_audio_opus_playout *playout, size_t *output_frames);
sulfur_status sulfur_audio_opus_receiver_reset(sulfur_audio_opus_receiver *receiver);

#ifdef __cplusplus
}
#endif

#endif
