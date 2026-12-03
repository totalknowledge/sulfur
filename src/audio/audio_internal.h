#ifndef SULFUR_AUDIO_INTERNAL_H
#define SULFUR_AUDIO_INTERNAL_H

#include <sulfur/audio.h>

typedef sulfur_status (*sulfur_audio_device_report_fn)(void *target,
                                                       const sulfur_audio_device_info *info);

/* Called on the backend's real-time thread. Fills every frame of
 * destination, which has the stream format. presentation_ns is the
 * monotonic time at which the first destination frame reaches the device
 * output, or 0 when the backend cannot tell. */
typedef void (*sulfur_audio_render_fn)(void *target, const sulfur_audio_buffer_view *destination,
                                       uint64_t presentation_ns);

/* initialize releases everything it acquired before returning a failure.
 * shutdown receives the state produced by a successful initialize.
 * enumerate_devices reports each device once and returns the first failing
 * report status. Reported strings are copied before report returns.
 * Playback hooks are all present or all absent. open_playback receives a
 * validated description and calls render only while the stream is started.
 * close_stream returns after the last render call. */
struct sulfur_audio_backend {
    sulfur_status (*initialize)(void *user, void **state);
    void (*shutdown)(void *state);
    sulfur_status (*enumerate_devices)(void *state, sulfur_audio_device_report_fn report, void *target);
    sulfur_status (*open_playback)(void *state, const sulfur_audio_playback_desc *desc,
                                   sulfur_audio_render_fn render, void *target, void **stream);
    sulfur_status (*start_stream)(void *stream);
    sulfur_status (*stop_stream)(void *stream);
    void (*close_stream)(void *stream);
    void *user;
};

#endif
