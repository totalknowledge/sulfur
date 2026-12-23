#ifndef SULFUR_FORMAT_AUDIO_OPUS_WEBTRANSPORT_H
#define SULFUR_FORMAT_AUDIO_OPUS_WEBTRANSPORT_H

#include <sulfur/format/audio/opus.h>
#include <sulfur/webtransport.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_audio_opus_webtransport sulfur_audio_opus_webtransport;

typedef enum sulfur_audio_opus_control_kind {
    SULFUR_AUDIO_OPUS_CONTROL_OFFER = 1,
    SULFUR_AUDIO_OPUS_CONTROL_ACCEPT,
    SULFUR_AUDIO_OPUS_CONTROL_REJECT,
    SULFUR_AUDIO_OPUS_CONTROL_STOP,
    SULFUR_AUDIO_OPUS_CONTROL_HELLO,
    SULFUR_AUDIO_OPUS_CONTROL_CLOCK,
    SULFUR_AUDIO_OPUS_CONTROL_OFFER_REJECTED,
} sulfur_audio_opus_control_kind;

typedef struct sulfur_audio_opus_control {
    sulfur_audio_opus_control_kind kind;
    sulfur_audio_opus_stream_description stream;
    bool voice;
} sulfur_audio_opus_control;

enum { SULFUR_AUDIO_OPUS_WEBTRANSPORT_VERSION = 1 };

typedef struct sulfur_audio_opus_webtransport_configuration {
    size_t max_tracks;
    uint8_t min_version, max_version;
    bool positional, voice;
} sulfur_audio_opus_webtransport_configuration;

sulfur_status sulfur_audio_opus_webtransport_create(sulfur_webtransport_session *session,
    sulfur_webtransport_stream *control, size_t max_receivers, sulfur_audio_opus_webtransport **bridge);
sulfur_status sulfur_audio_opus_webtransport_create_negotiated(sulfur_webtransport_session *session,
    sulfur_webtransport_stream *control, const sulfur_audio_opus_webtransport_configuration *config,
    sulfur_audio_opus_webtransport **bridge);
sulfur_status sulfur_audio_opus_webtransport_get_protocol(const sulfur_audio_opus_webtransport *bridge,
    uint8_t *version, bool *positional, bool *voice);
void sulfur_audio_opus_webtransport_destroy(sulfur_audio_opus_webtransport *bridge);
sulfur_status sulfur_audio_opus_webtransport_bind(sulfur_audio_opus_webtransport *bridge, uint32_t stream_id,
    sulfur_audio_opus_receiver *receiver);
sulfur_status sulfur_audio_opus_webtransport_offer(sulfur_audio_opus_webtransport *bridge, sulfur_audio_opus_sender *sender);

sulfur_status sulfur_audio_opus_webtransport_control_send(sulfur_audio_opus_webtransport *bridge,
    const sulfur_audio_opus_control *message);
sulfur_status sulfur_audio_opus_webtransport_control_receive(sulfur_audio_opus_webtransport *bridge,
    sulfur_audio_opus_control *message);
sulfur_status sulfur_audio_opus_webtransport_flush(sulfur_audio_opus_webtransport *bridge);

sulfur_status sulfur_audio_opus_webtransport_send(sulfur_audio_opus_webtransport *bridge,
    sulfur_audio_opus_sender *sender, uint64_t media_frame, const sulfur_audio_buffer_view *source,
    const sulfur_vec3d *position, uint32_t lifetime_milliseconds, bool *packet_consumed);
sulfur_status sulfur_audio_opus_webtransport_capture(sulfur_audio_opus_webtransport *bridge,
    sulfur_audio_opus_sender *sender, sulfur_audio_stream *capture, uint64_t media_frame,
    const sulfur_vec3d *position, uint32_t lifetime_milliseconds, bool *packet_consumed);
sulfur_status sulfur_audio_opus_webtransport_receive(sulfur_audio_opus_webtransport *bridge,
    size_t max_datagrams, size_t *routed, size_t *discarded);

sulfur_status sulfur_audio_opus_webtransport_publish_clock(sulfur_audio_opus_webtransport *bridge,
    uint32_t stream_id, const sulfur_audio_clock *media_clock);
sulfur_status sulfur_audio_opus_webtransport_playout(sulfur_audio_opus_webtransport *bridge, uint32_t stream_id,
    const sulfur_audio_clock *playback_clock, uint64_t audio_frame, sulfur_audio_opus_playout *playout,
    size_t *output_frames);
sulfur_status sulfur_audio_opus_webtransport_video_sync(sulfur_audio_opus_webtransport *bridge, uint32_t stream_id,
    const sulfur_audio_clock *playback_clock, uint64_t video_pts_nanoseconds, uint64_t video_duration_nanoseconds,
    uint64_t now_nanoseconds, sulfur_audio_video_sync_result *result);

#ifdef __cplusplus
}
#endif

#endif
