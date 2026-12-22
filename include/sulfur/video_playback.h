#ifndef SULFUR_VIDEO_PLAYBACK_H
#define SULFUR_VIDEO_PLAYBACK_H

#include <sulfur/audio.h>
#include <sulfur/event.h>
#include <sulfur/video.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_video_playback sulfur_video_playback;

typedef enum sulfur_video_playback_state {
    SULFUR_VIDEO_STOPPED,
    SULFUR_VIDEO_PLAYING,
    SULFUR_VIDEO_PAUSED,
    SULFUR_VIDEO_BUFFERING,
    SULFUR_VIDEO_ENDED,
} sulfur_video_playback_state;

typedef sulfur_status (*sulfur_video_playback_seek_function)(uint64_t position_nanoseconds, void *user);

typedef struct sulfur_video_playback_source {
    sulfur_status (*read_video)(void *user, sulfur_video_frame **frame, bool *eof);
    sulfur_status (*read_audio)(void *user, sulfur_audio_buffer_view *samples, uint64_t *first_sample, bool *eof);
    void (*destroy)(void *user);
} sulfur_video_playback_source;

typedef struct sulfur_video_playback_configuration {
    size_t queue_frames, preload_frames;
    uint64_t duration_ns, default_frame_duration_ns;
    sulfur_video_playback_seek_function seek;
    void *user;
    sulfur_event_context *events;
    uint64_t event_id;
} sulfur_video_playback_configuration;

typedef struct sulfur_video_load_options {
    sulfur_audio_context *audio;
    sulfur_event_context *events;
    uint64_t event_id;
    bool muted;
} sulfur_video_load_options;

sulfur_status sulfur_video_load(const char *location, sulfur_video_playback **playback);
sulfur_status sulfur_video_load_memory(const void *data, size_t size, sulfur_video_playback **playback);
sulfur_status sulfur_video_load_with_options(const char *location, const sulfur_video_load_options *options,
    sulfur_video_playback **playback);
sulfur_status sulfur_video_load_memory_with_options(const void *data, size_t size, const sulfur_video_load_options *options,
    sulfur_video_playback **playback);

typedef struct sulfur_video_playback_event {
    uint64_t id, position_ns;
    sulfur_video_playback_state state;
} sulfur_video_playback_event;

const sulfur_event_type *sulfur_video_playback_event_type(void);
sulfur_status sulfur_video_playback_create(const sulfur_video_playback_configuration *config, sulfur_video_playback **playback);
sulfur_status sulfur_video_playback_create_with_source(const sulfur_video_playback_configuration *config,
    const sulfur_video_playback_source *source, sulfur_audio_context *audio, sulfur_video_playback **playback);
void sulfur_video_playback_destroy(sulfur_video_playback *playback);
sulfur_status sulfur_video_playback_queue(sulfur_video_playback *playback, sulfur_video_frame *frame);
void sulfur_video_playback_end_input(sulfur_video_playback *playback);
sulfur_status sulfur_video_playback_play(sulfur_video_playback *playback, uint64_t now_nanoseconds);
sulfur_status sulfur_video_playback_pause(sulfur_video_playback *playback);
sulfur_status sulfur_video_playback_stop(sulfur_video_playback *playback);
sulfur_status sulfur_video_playback_seek(sulfur_video_playback *playback, uint64_t position_nanoseconds);
sulfur_status sulfur_video_playback_speed(sulfur_video_playback *playback, double speed);
sulfur_status sulfur_video_playback_loop(sulfur_video_playback *playback, bool enabled, uint64_t start_nanoseconds, uint64_t end_nanoseconds);
sulfur_status sulfur_video_playback_step(sulfur_video_playback *playback, sulfur_video_frame **frame);
sulfur_status sulfur_video_playback_update(sulfur_video_playback *playback, uint64_t now_nanoseconds,
    const sulfur_audio_clock *active_audio, sulfur_video_frame **frame);
bool sulfur_video_playback_has_audio(const sulfur_video_playback *playback);
sulfur_status sulfur_video_playback_set_audio_gain(sulfur_video_playback *playback, float gain);
sulfur_status sulfur_video_playback_get_audio_gain(const sulfur_video_playback *playback, float *gain);
sulfur_status sulfur_video_playback_set_muted(sulfur_video_playback *playback, bool muted);
sulfur_status sulfur_video_playback_get_muted(const sulfur_video_playback *playback, bool *muted);
/* The renderer and bus are borrowed. Serialize playback calls with renderer operations. */
sulfur_status sulfur_video_playback_set_audio_route(sulfur_video_playback *playback, sulfur_audio_renderer *renderer,
    sulfur_audio_gain_bus *bus);
sulfur_video_playback_state sulfur_video_playback_get_state(const sulfur_video_playback *playback);
const char *sulfur_video_playback_backend(const sulfur_video_playback *playback);
uint64_t sulfur_video_playback_position(const sulfur_video_playback *playback);
uint64_t sulfur_video_playback_duration(const sulfur_video_playback *playback);

#ifdef __cplusplus
}
#endif

#endif
