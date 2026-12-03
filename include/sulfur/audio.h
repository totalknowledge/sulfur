#ifndef SULFUR_AUDIO_H
#define SULFUR_AUDIO_H

#include <sulfur/status.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_audio_context sulfur_audio_context;
typedef struct sulfur_audio_backend sulfur_audio_backend;
typedef struct sulfur_audio_stream sulfur_audio_stream;
typedef uint64_t sulfur_audio_device_id;

/* Backends never assign this ID to a device. */
#define SULFUR_AUDIO_DEFAULT_DEVICE ((sulfur_audio_device_id)0)

enum {
    SULFUR_AUDIO_DEVICE_PLAYBACK = 1U,
    SULFUR_AUDIO_DEVICE_CAPTURE = 2U,
};

typedef struct sulfur_audio_device_info {
    sulfur_audio_device_id id;
    const char *name;
    const char *description;
    uint32_t directions;
    uint32_t default_directions;
} sulfur_audio_device_info;

enum {
    SULFUR_AUDIO_MAX_CHANNELS = 64,
};

typedef enum sulfur_audio_sample_type {
    SULFUR_AUDIO_SAMPLE_U8 = 1,
    SULFUR_AUDIO_SAMPLE_S16,
    SULFUR_AUDIO_SAMPLE_S24,
    SULFUR_AUDIO_SAMPLE_S24_32,
    SULFUR_AUDIO_SAMPLE_S32,
    SULFUR_AUDIO_SAMPLE_F32,
    SULFUR_AUDIO_SAMPLE_F64,
} sulfur_audio_sample_type;

typedef enum sulfur_audio_sample_layout {
    SULFUR_AUDIO_INTERLEAVED = 1,
    SULFUR_AUDIO_PLANAR,
} sulfur_audio_sample_layout;

typedef enum sulfur_audio_channel {
    SULFUR_AUDIO_CHANNEL_UNPOSITIONED,
    SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
    SULFUR_AUDIO_CHANNEL_FRONT_RIGHT,
    SULFUR_AUDIO_CHANNEL_FRONT_CENTER,
    SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY,
    SULFUR_AUDIO_CHANNEL_BACK_LEFT,
    SULFUR_AUDIO_CHANNEL_BACK_RIGHT,
    SULFUR_AUDIO_CHANNEL_FRONT_LEFT_OF_CENTER,
    SULFUR_AUDIO_CHANNEL_FRONT_RIGHT_OF_CENTER,
    SULFUR_AUDIO_CHANNEL_BACK_CENTER,
    SULFUR_AUDIO_CHANNEL_SIDE_LEFT,
    SULFUR_AUDIO_CHANNEL_SIDE_RIGHT,
    SULFUR_AUDIO_CHANNEL_TOP_CENTER,
    SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT,
    SULFUR_AUDIO_CHANNEL_TOP_FRONT_CENTER,
    SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT,
    SULFUR_AUDIO_CHANNEL_TOP_BACK_LEFT,
    SULFUR_AUDIO_CHANNEL_TOP_BACK_CENTER,
    SULFUR_AUDIO_CHANNEL_TOP_BACK_RIGHT,
    SULFUR_AUDIO_CHANNEL_FRONT_LEFT_WIDE,
    SULFUR_AUDIO_CHANNEL_FRONT_RIGHT_WIDE,
    SULFUR_AUDIO_CHANNEL_TOP_SIDE_LEFT,
    SULFUR_AUDIO_CHANNEL_TOP_SIDE_RIGHT,
    SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY_2,
} sulfur_audio_channel;

/* Samples use native byte order. Integer samples are signed except U8, whose
 * silence is 128. S24 packs 24 bits into three bytes. S24_32 stores a
 * sign-extended 24-bit sample in 32 bits. A frame holds one sample for every
 * channel. Unpositioned channels may repeat; other positions may not. */
typedef struct sulfur_audio_format {
    sulfur_audio_sample_type sample_type;
    sulfur_audio_sample_layout layout;
    uint32_t sample_rate;
    uint32_t channel_count;
    sulfur_audio_channel channels[SULFUR_AUDIO_MAX_CHANNELS];
} sulfur_audio_format;

/* Interleaved views use planes[0]. Planar views use one plane per channel.
 * Views borrow their memory. */
typedef struct sulfur_audio_buffer_view {
    sulfur_audio_format format;
    void *planes[SULFUR_AUDIO_MAX_CHANNELS];
    size_t frames;
} sulfur_audio_buffer_view;

typedef struct sulfur_audio_buffer sulfur_audio_buffer;

/* device is SULFUR_AUDIO_DEFAULT_DEVICE or a playback device from the
 * context's device snapshot. The stream plays samples in format and queues up
 * to queue_frames frames ahead of the device. */
typedef struct sulfur_audio_playback_desc {
    sulfur_audio_device_id device;
    sulfur_audio_format format;
    size_t queue_frames;
} sulfur_audio_playback_desc;

/* A stream timeline counts frames since the stream was created, including
 * silence the device played while the queue was empty. Times are nanoseconds
 * of the system monotonic clock (CLOCK_MONOTONIC on Linux), the timebase of
 * Event Loop, Runtime and Input timestamps. frame is the first frame of the
 * most recent device buffer and monotonic_ns is when it reaches the device
 * output. timed is false until the backend reports timing. */
typedef struct sulfur_audio_clock {
    uint64_t frame;
    uint64_t monotonic_ns;
    uint64_t rendered_frames;
    uint64_t write_frame;
    uint32_t sample_rate;
    bool timed;
} sulfur_audio_clock;

sulfur_status sulfur_audio_format_validate(const sulfur_audio_format *format);
bool sulfur_audio_format_equal(const sulfur_audio_format *first, const sulfur_audio_format *second);
sulfur_status sulfur_audio_sample_size(sulfur_audio_sample_type sample_type, size_t *bytes);
sulfur_status sulfur_audio_format_frame_size(const sulfur_audio_format *format, size_t *bytes);
sulfur_status sulfur_audio_format_storage_size(const sulfur_audio_format *format, size_t frames,
                                               size_t *bytes);

/* Buffers own zero-initialized silent storage for a fixed number of frames.
 * Create and destroy them outside real-time execution. */
sulfur_status sulfur_audio_buffer_create(const sulfur_audio_format *format, size_t frames,
                                         sulfur_audio_buffer **buffer);
void sulfur_audio_buffer_destroy(sulfur_audio_buffer *buffer);
sulfur_status sulfur_audio_buffer_get_view(sulfur_audio_buffer *buffer, sulfur_audio_buffer_view *view);

/* View operations do not allocate, block or call back, and are real-time safe.
 * Conversion requires the same sample rate and channel positions, changes
 * sample type and layout, and requires non-overlapping views. Float to integer
 * conversion rounds to nearest and saturates; NaN becomes silence. */
sulfur_status sulfur_audio_buffer_view_validate(const sulfur_audio_buffer_view *view);
sulfur_status sulfur_audio_buffer_view_slice(const sulfur_audio_buffer_view *view, size_t first_frame,
                                             size_t frames, sulfur_audio_buffer_view *slice);
sulfur_status sulfur_audio_buffer_view_silence(const sulfur_audio_buffer_view *view);
sulfur_status sulfur_audio_buffer_view_convert(const sulfur_audio_buffer_view *source,
                                               const sulfur_audio_buffer_view *destination);

/* Resources hold immutable samples that any number of sources share. Create
 * copies samples in their format. Each retain adds a reference, and destroy
 * drops one; the last drop frees the samples. Create, retain and destroy
 * outside real-time execution. Views of a resource are read-only. */
typedef struct sulfur_audio_resource sulfur_audio_resource;

sulfur_status sulfur_audio_resource_create(const sulfur_audio_buffer_view *samples,
                                           sulfur_audio_resource **resource);
sulfur_status sulfur_audio_resource_retain(const sulfur_audio_resource *resource,
                                           sulfur_audio_resource **reference);
void sulfur_audio_resource_destroy(sulfur_audio_resource *resource);
sulfur_status sulfur_audio_resource_get_view(const sulfur_audio_resource *resource,
                                             sulfur_audio_buffer_view *view);

/* Generators fill destination, which has the generator format, with frames
 * starting at frame of the source timeline and report how many they made.
 * Fewer frames than requested end the source. */
typedef sulfur_status (*sulfur_audio_generate_fn)(void *user, uint64_t frame,
                                                  const sulfur_audio_buffer_view *destination,
                                                  size_t *frames_generated);

/* A source supplies samples from a shared resource, which it retains, or from
 * a generator. Each source has its own position and looping; callers
 * serialize access to one source. Reads convert into any sample type and
 * layout with the source's sample rate and channel positions, and fewer
 * frames than requested mean the end. Resource reads, seeks and looping do
 * not allocate or block; generator reads are real-time safe when the
 * generator is. Only resource sources loop. */
typedef struct sulfur_audio_source sulfur_audio_source;

sulfur_status sulfur_audio_source_create_resource(const sulfur_audio_resource *resource,
                                                  sulfur_audio_source **source);
sulfur_status sulfur_audio_source_create_generator(const sulfur_audio_format *format,
                                                   sulfur_audio_generate_fn generate, void *user,
                                                   sulfur_audio_source **source);
void sulfur_audio_source_destroy(sulfur_audio_source *source);
sulfur_status sulfur_audio_source_get_format(const sulfur_audio_source *source, sulfur_audio_format *format);
sulfur_status sulfur_audio_source_set_looping(sulfur_audio_source *source, bool looping);
sulfur_status sulfur_audio_source_seek(sulfur_audio_source *source, uint64_t frame);
sulfur_status sulfur_audio_source_read(sulfur_audio_source *source, const sulfur_audio_buffer_view *destination,
                                       size_t *frames_read);

/* A sound object is one independent playback and spatial occurrence. A
 * resource is the reusable definition, and any number of sounds can play it
 * with their own schedule, position, looping, gain and spatial state. A
 * resource sound retains its resource; a generator sound owns its generator
 * source. Create and destroy sounds outside real-time execution.
 *
 * A sound runs on a caller timeline of frames at the sound's sample rate,
 * normally a playback stream timeline. Render and mix produce consecutive
 * windows of it: each call starts at or after the end of the previous one, and
 * a gap advances the sound as if it had been rendered. Start, stop, pause and
 * resume take timeline frames; frames before the next window take effect at
 * its start. Start restarts the sound from source frame 0 and clears stop,
 * pause and resume. A stop at or before the start frame cancels the start.
 * Pause and resume do nothing for a sound that is not started, and resume
 * does nothing without a pending pause; a resume continues at the paused
 * source position. One stop, one pause and one resume are pending at a time. Callers serialize access to one sound.
 * Everything except create and destroy neither allocates nor blocks; generator
 * sounds are real-time safe when the generator is. */
typedef struct sulfur_audio_sound sulfur_audio_sound;

typedef enum sulfur_audio_sound_state {
    SULFUR_AUDIO_SOUND_STOPPED = 1,
    SULFUR_AUDIO_SOUND_SCHEDULED,
    SULFUR_AUDIO_SOUND_PLAYING,
    SULFUR_AUDIO_SOUND_PAUSED,
} sulfur_audio_sound_state;

/* state describes the sound at frame, the end of the last rendered window.
 * played_frames counts source frames played since the last start, including
 * repetitions. ended is true once a non-looping source ran out. */
typedef struct sulfur_audio_sound_status {
    sulfur_audio_sound_state state;
    uint64_t frame;
    uint64_t played_frames;
    bool ended;
} sulfur_audio_sound_status;

/* Spatial state of a sound in the coordinate system of its listener; Audio
 * imposes no global coordinate system. Lengths are in metres. direction need
 * not be unit length but must not be zero. The attenuation region is an
 * ellipsoid pair along direction: full gain within min_front ahead and
 * min_back behind, silence beyond max_front and max_back. spatialize false
 * plays the sound without panning. Spatial rendering is planned; sounds store
 * and validate this state for it. */
typedef struct sulfur_audio_sound_spatial {
    double position[3];
    double direction[3];
    double min_front;
    double min_back;
    double max_front;
    double max_back;
    bool spatialize;
} sulfur_audio_sound_spatial;

sulfur_status sulfur_audio_sound_create(const sulfur_audio_resource *resource, sulfur_audio_sound **sound);
sulfur_status sulfur_audio_sound_create_generator(const sulfur_audio_format *format,
                                                  sulfur_audio_generate_fn generate, void *user,
                                                  sulfur_audio_sound **sound);
void sulfur_audio_sound_destroy(sulfur_audio_sound *sound);
sulfur_status sulfur_audio_sound_get_format(const sulfur_audio_sound *sound, sulfur_audio_format *format);

/* Only resource sounds loop. Gain is linear, finite and not negative; new
 * sounds have gain 1. New sounds are at the origin facing +Z, spatialized,
 * with min 1 and max 10 in both directions. */
sulfur_status sulfur_audio_sound_set_looping(sulfur_audio_sound *sound, bool looping);
sulfur_status sulfur_audio_sound_set_gain(sulfur_audio_sound *sound, float gain);
sulfur_status sulfur_audio_sound_get_gain(const sulfur_audio_sound *sound, float *gain);
sulfur_status sulfur_audio_sound_set_spatial(sulfur_audio_sound *sound, const sulfur_audio_sound_spatial *spatial);
sulfur_status sulfur_audio_sound_get_spatial(const sulfur_audio_sound *sound, sulfur_audio_sound_spatial *spatial);

sulfur_status sulfur_audio_sound_start(sulfur_audio_sound *sound, uint64_t frame);
sulfur_status sulfur_audio_sound_stop(sulfur_audio_sound *sound, uint64_t frame);
sulfur_status sulfur_audio_sound_pause(sulfur_audio_sound *sound, uint64_t frame);
sulfur_status sulfur_audio_sound_resume(sulfur_audio_sound *sound, uint64_t frame);
sulfur_status sulfur_audio_sound_get_status(const sulfur_audio_sound *sound, sulfur_audio_sound_status *status);

/* Render writes the window of destination->frames frames starting at timeline
 * frame into destination: the sound times its gain while it plays, silence
 * otherwise. Mix adds the same samples to destination instead, so several
 * sounds share one buffer; mix destinations hold F32 or F64 samples.
 * destination needs the sound's sample rate and channel positions and may use
 * any layout. Invalid arguments change nothing. A failing generator leaves
 * the sound at the frame where it failed; earlier frames of the window are
 * written and later ones are not. */
sulfur_status sulfur_audio_sound_render(sulfur_audio_sound *sound, uint64_t frame,
                                        const sulfur_audio_buffer_view *destination);
sulfur_status sulfur_audio_sound_mix(sulfur_audio_sound *sound, uint64_t frame,
                                     const sulfur_audio_buffer_view *destination);

/* Contexts are independent and are not bound to a device, stream or Vulkan.
 * Callers serialize access to one context. Backend descriptors are immutable
 * and borrowed for as long as they are active in a context. A context owns
 * the state of its active backend and shuts it down before destruction. */
sulfur_status sulfur_audio_context_create(sulfur_audio_context **context);
void sulfur_audio_context_destroy(sulfur_audio_context *context);
sulfur_status sulfur_audio_backend_initialize(sulfur_audio_context *context,
                                               const sulfur_audio_backend *backend);
sulfur_status sulfur_audio_backend_shutdown(sulfur_audio_context *context);
const sulfur_audio_backend *sulfur_audio_context_backend(const sulfur_audio_context *context);

/* Refresh replaces the device snapshot and may block while the backend queries
 * its audio service. A failed refresh keeps the previous snapshot. Device
 * strings are borrowed until the next successful refresh, backend shutdown or
 * context destruction. */
sulfur_status sulfur_audio_device_refresh(sulfur_audio_context *context);
sulfur_status sulfur_audio_device_count(const sulfur_audio_context *context, size_t *count);
sulfur_status sulfur_audio_device_at(const sulfur_audio_context *context, size_t index,
                                     sulfur_audio_device_info *info);
sulfur_status sulfur_audio_device_get(const sulfur_audio_context *context,
                                      sulfur_audio_device_id device_id,
                                      sulfur_audio_device_info *info);

/* Streams belong to their context. Backend shutdown and context destruction
 * destroy the remaining streams. Create, start, stop and destroy are control
 * operations and may block. A new stream is stopped and plays silence when
 * its queue runs empty. */
sulfur_status sulfur_audio_playback_create(sulfur_audio_context *context,
                                           const sulfur_audio_playback_desc *desc,
                                           sulfur_audio_stream **stream);
void sulfur_audio_stream_destroy(sulfur_audio_stream *stream);
sulfur_status sulfur_audio_stream_start(sulfur_audio_stream *stream);
sulfur_status sulfur_audio_stream_stop(sulfur_audio_stream *stream);
sulfur_status sulfur_audio_stream_get_format(const sulfur_audio_stream *stream,
                                             sulfur_audio_format *format);

/* One producer thread writes while the device consumes. Writes neither block
 * nor allocate. A write converts the source's sample type and layout into the
 * stream format and queues as many frames as fit. */
sulfur_status sulfur_audio_stream_writable(const sulfur_audio_stream *stream, size_t *frames);
sulfur_status sulfur_audio_stream_write(sulfur_audio_stream *stream,
                                        const sulfur_audio_buffer_view *source, size_t *frames_written);

/* Schedules source to start at a timeline frame. Silence fills any gap after
 * the queued frames. Frames scheduled before write_frame are late and are
 * dropped. frames_consumed counts dropped and queued source frames; it is 0
 * while the gap does not fit yet. Real-time safe like write. */
sulfur_status sulfur_audio_stream_write_at(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *source,
                                           uint64_t frame, size_t *frames_consumed);

/* Reads the stream clock without blocking. The conversions extrapolate the
 * clock at its sample rate, assuming the stream keeps playing. */
sulfur_status sulfur_audio_stream_get_clock(const sulfur_audio_stream *stream, sulfur_audio_clock *clock);
sulfur_status sulfur_audio_clock_frame_at(const sulfur_audio_clock *clock, uint64_t monotonic_ns,
                                          uint64_t *frame);
sulfur_status sulfur_audio_clock_time_at(const sulfur_audio_clock *clock, uint64_t frame,
                                         uint64_t *monotonic_ns);

/* Backend without a device for rendering to buffers faster than real time.
 * It reports no devices and opens playback streams on the default device.
 * Its streams render only when sulfur_audio_offline_render is called and
 * never report timing, so their clocks stay untimed; schedule by frame. */
const sulfur_audio_backend *sulfur_audio_offline_backend(void);

/* Renders the next destination->frames frames of a started offline stream's
 * timeline into destination, as a device would: queued frames, then silence.
 * destination needs the stream's sample rate and channel positions and may
 * use another sample type and layout. One consumer thread renders while one
 * producer writes. Does not allocate, block or call back. */
sulfur_status sulfur_audio_offline_render(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *destination);

#ifdef __cplusplus
}
#endif

#endif
