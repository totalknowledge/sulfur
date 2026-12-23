#ifndef SULFUR_FORMAT_VIDEO_RECORDING_H
#define SULFUR_FORMAT_VIDEO_RECORDING_H

#include <sulfur/format/audio/opus.h>
#include <sulfur/format/webm.h>
#include <sulfur/video.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_video_recording sulfur_video_recording;

typedef struct sulfur_video_recording_configuration {
    sulfur_video_codec_configuration video;
    const char *preferred_backend;
    bool allow_fallback;
    sulfur_audio_format audio;
    sulfur_audio_encoder_options audio_options;
    sulfur_webm_limits limits;
    size_t queue_packets;
} sulfur_video_recording_configuration;

typedef struct sulfur_video_recording_inputs {
    sulfur_audio_source *audio_source;
    sulfur_audio_renderer *audio_renderer;
} sulfur_video_recording_inputs;

void sulfur_video_recording_configuration_default(sulfur_video_recording_configuration *config);
sulfur_status sulfur_video_recording_create(const sulfur_video_recording_configuration *config,
    const sulfur_video_recording_inputs *inputs, const char *path, sulfur_video_recording **recording);
sulfur_status sulfur_video_recording_open(const sulfur_video_context *context,
    const sulfur_video_recording_configuration *config, const char *path, sulfur_video_recording **recording);
sulfur_status sulfur_video_recording_submit_frame(sulfur_video_recording *recording, const sulfur_video_frame *frame);
sulfur_status sulfur_video_recording_submit_audio(sulfur_video_recording *recording, const sulfur_audio_buffer_view *audio);
sulfur_status sulfur_video_recording_capture(sulfur_video_recording *recording, sulfur_video_capture_source source,
    uint64_t timestamp_nanoseconds, uint64_t duration_nanoseconds);
sulfur_status sulfur_video_recording_finalize(sulfur_video_recording *recording);
const char *sulfur_video_recording_backend(const sulfur_video_recording *recording);
void sulfur_video_recording_destroy(sulfur_video_recording *recording);

#ifdef __cplusplus
}
#endif

#endif
