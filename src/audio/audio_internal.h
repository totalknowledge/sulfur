#ifndef SULFUR_AUDIO_INTERNAL_H
#define SULFUR_AUDIO_INTERNAL_H

#include <sulfur/audio.h>

void sulfur_audio_apply_buffer_gain(const sulfur_audio_buffer_view *view, float gain);
void sulfur_audio_source_reverse(sulfur_audio_source *source, bool reverse);

sulfur_status sulfur_audio_mix_block(sulfur_audio_mixer *mixer, uint64_t frame,
                                      const sulfur_audio_buffer_view *destination, bool allow_acceleration);
sulfur_status sulfur_audio_playback_queue(const sulfur_audio_stream *stream, uint64_t *frame,
                                          size_t *queued, size_t *writable);

typedef sulfur_status (*sulfur_audio_device_report_fn)(void *target,
                                                       const sulfur_audio_device_information *info);

typedef void (*sulfur_audio_render_fn)(void *target, const sulfur_audio_buffer_view *destination,
                                       uint64_t presentation_ns);

typedef void (*sulfur_audio_capture_fn)(void *target, const sulfur_audio_buffer_view *source, uint64_t capture_ns);

typedef void (*sulfur_audio_devices_changed_fn)(void *target);

typedef void (*sulfur_audio_stream_lost_fn)(void *target);

struct sulfur_audio_backend {
    sulfur_status (*initialize)(void *user, void **state);
    void (*shutdown)(void *state);
    sulfur_status (*enumerate_devices)(void *state, sulfur_audio_device_report_fn report, void *target);
    sulfur_status (*watch_devices)(void *state, sulfur_audio_devices_changed_fn changed, void *target);
    sulfur_status (*open_playback)(void *state, const sulfur_audio_playback_description *desc,
                                   sulfur_audio_render_fn render, sulfur_audio_stream_lost_fn lost, void *target,
                                   void **stream);
    sulfur_status (*open_capture)(void *state, const sulfur_audio_capture_description *desc,
                                  sulfur_audio_capture_fn capture, sulfur_audio_stream_lost_fn lost, void *target,
                                  void **stream);
    sulfur_status (*start_stream)(void *stream);
    sulfur_status (*stop_stream)(void *stream);
    void (*close_stream)(void *stream);
    void *user;
};

sulfur_audio_object_position_function sulfur_audio_element_position_provider(const sulfur_audio_element *element,
                                                                       void **user);

#endif
