#ifndef SULFUR_AUDIO_H
#define SULFUR_AUDIO_H

#include <sulfur/math/quaternion.h>
#include <sulfur/math/vector.h>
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

#define SULFUR_AUDIO_DEFAULT_DEVICE ((sulfur_audio_device_id)0)

enum {
    SULFUR_AUDIO_DEVICE_PLAYBACK = 1U,
    SULFUR_AUDIO_DEVICE_CAPTURE = 2U,
};

typedef struct sulfur_audio_device_information {
    sulfur_audio_device_id id;
    const char *name;
    const char *description;
    uint32_t directions;
    uint32_t default_directions;
} sulfur_audio_device_information;

typedef enum sulfur_audio_device_event_type {
    SULFUR_AUDIO_DEVICE_ADDED = 1,
    SULFUR_AUDIO_DEVICE_REMOVED,
    SULFUR_AUDIO_DEVICE_DEFAULT_CHANGED,
} sulfur_audio_device_event_type;

typedef struct sulfur_audio_device_event {
    sulfur_audio_device_event_type type;
    sulfur_audio_device_id device;
    uint32_t directions;
} sulfur_audio_device_event;

typedef enum sulfur_audio_stream_state {
    SULFUR_AUDIO_STREAM_STOPPED = 1,
    SULFUR_AUDIO_STREAM_RUNNING,
    SULFUR_AUDIO_STREAM_DISCONNECTED,
} sulfur_audio_stream_state;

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
    SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_CENTER,
    SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_LEFT,
    SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_RIGHT,
    SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_LEFT,
    SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_RIGHT,
} sulfur_audio_channel;

typedef struct sulfur_audio_format {
    sulfur_audio_sample_type sample_type;
    sulfur_audio_sample_layout layout;
    uint32_t sample_rate;
    uint32_t channel_count;
    sulfur_audio_channel channels[SULFUR_AUDIO_MAX_CHANNELS];
} sulfur_audio_format;

typedef struct sulfur_audio_buffer_view {
    sulfur_audio_format format;
    void *planes[SULFUR_AUDIO_MAX_CHANNELS];
    size_t frames;
} sulfur_audio_buffer_view;

typedef struct sulfur_audio_buffer sulfur_audio_buffer;

typedef struct sulfur_audio_playback_description {
    sulfur_audio_device_id device;
    sulfur_audio_format format;
    size_t queue_frames;
} sulfur_audio_playback_description;

typedef struct sulfur_audio_capture_description {
    sulfur_audio_device_id device;
    sulfur_audio_format format;
    size_t queue_frames;
} sulfur_audio_capture_description;

typedef struct sulfur_audio_clock {
    uint64_t frame;
    uint64_t monotonic_ns;
    uint64_t rendered_frames;
    uint64_t write_frame;
    uint64_t dropped_frames;
    uint32_t sample_rate;
    bool timed;
} sulfur_audio_clock;

typedef enum sulfur_audio_video_action {
    SULFUR_AUDIO_VIDEO_HOLD,
    SULFUR_AUDIO_VIDEO_PRESENT,
    SULFUR_AUDIO_VIDEO_DROP,
} sulfur_audio_video_action;

typedef struct sulfur_audio_video_sync_result {
    uint64_t presentation_ns;
    sulfur_audio_video_action action;
} sulfur_audio_video_sync_result;

sulfur_status sulfur_audio_format_validate(const sulfur_audio_format *format);
bool sulfur_audio_format_equal(const sulfur_audio_format *first, const sulfur_audio_format *second);
sulfur_status sulfur_audio_sample_size(sulfur_audio_sample_type sample_type, size_t *bytes);
sulfur_status sulfur_audio_format_frame_size(const sulfur_audio_format *format, size_t *bytes);
sulfur_status sulfur_audio_format_storage_size(const sulfur_audio_format *format, size_t frames,
                                               size_t *bytes);

sulfur_status sulfur_audio_buffer_create(const sulfur_audio_format *format, size_t frames,
                                         sulfur_audio_buffer **buffer);
void sulfur_audio_buffer_destroy(sulfur_audio_buffer *buffer);
sulfur_status sulfur_audio_buffer_get_view(sulfur_audio_buffer *buffer, sulfur_audio_buffer_view *view);

sulfur_status sulfur_audio_buffer_view_validate(const sulfur_audio_buffer_view *view);
sulfur_status sulfur_audio_buffer_view_slice(const sulfur_audio_buffer_view *view, size_t first_frame,
                                             size_t frames, sulfur_audio_buffer_view *slice);
sulfur_status sulfur_audio_buffer_view_silence(const sulfur_audio_buffer_view *view);
sulfur_status sulfur_audio_buffer_view_downmix_mono(const sulfur_audio_buffer_view *source, float *samples);
sulfur_status sulfur_audio_buffer_view_convert(const sulfur_audio_buffer_view *source,
                                               const sulfur_audio_buffer_view *destination);

#define SULFUR_AUDIO_MAX_PITCH 4.0f

typedef struct sulfur_audio_resampler sulfur_audio_resampler;

sulfur_status sulfur_audio_resampler_create(const sulfur_audio_format *input, uint32_t output_rate,
                                            sulfur_audio_resampler **resampler);
void sulfur_audio_resampler_destroy(sulfur_audio_resampler *resampler);
sulfur_status sulfur_audio_resampler_set_pitch(sulfur_audio_resampler *resampler, float pitch);
sulfur_status sulfur_audio_resampler_reset(sulfur_audio_resampler *resampler);
sulfur_status sulfur_audio_resampler_latency(const sulfur_audio_resampler *resampler, size_t *input_frames);
sulfur_status sulfur_audio_resampler_process(sulfur_audio_resampler *resampler, const sulfur_audio_buffer_view *input,
                                             size_t *input_consumed, const sulfur_audio_buffer_view *output,
                                             size_t *output_produced);

typedef struct sulfur_audio_resource sulfur_audio_resource;

sulfur_status sulfur_audio_resource_create(const sulfur_audio_buffer_view *samples,
                                           sulfur_audio_resource **resource);
sulfur_status sulfur_audio_resource_retain(const sulfur_audio_resource *resource,
                                           sulfur_audio_resource **reference);
void sulfur_audio_resource_destroy(sulfur_audio_resource *resource);
sulfur_status sulfur_audio_resource_get_view(const sulfur_audio_resource *resource,
                                             sulfur_audio_buffer_view *view);

typedef sulfur_status (*sulfur_audio_generate_function)(void *user, uint64_t frame,
                                                  const sulfur_audio_buffer_view *destination,
                                                  size_t *frames_generated);

typedef struct sulfur_audio_source sulfur_audio_source;

sulfur_status sulfur_audio_source_create_resource(const sulfur_audio_resource *resource,
                                                  sulfur_audio_source **source);
sulfur_status sulfur_audio_source_create_generator(const sulfur_audio_format *format,
                                                   sulfur_audio_generate_function generate, void *user,
                                                   sulfur_audio_source **source);
sulfur_status sulfur_audio_source_create_stream(const sulfur_audio_format *format, size_t queue_frames,
                                                sulfur_audio_source **source);
void sulfur_audio_source_destroy(sulfur_audio_source *source);
sulfur_status sulfur_audio_source_stream_writable(const sulfur_audio_source *source, size_t *frames);
sulfur_status sulfur_audio_source_stream_write(sulfur_audio_source *source, const sulfur_audio_buffer_view *samples,
                                               size_t *frames_written);
sulfur_status sulfur_audio_source_stream_end(sulfur_audio_source *source);
sulfur_status sulfur_audio_source_stream_clear(sulfur_audio_source *source);
sulfur_status sulfur_audio_source_stream_starved(const sulfur_audio_source *source, uint64_t *frames);
sulfur_status sulfur_audio_source_get_format(const sulfur_audio_source *source, sulfur_audio_format *format);
sulfur_status sulfur_audio_source_set_looping(sulfur_audio_source *source, bool looping);
sulfur_status sulfur_audio_source_set_loop_region(sulfur_audio_source *source, uint64_t first, uint64_t end);
sulfur_status sulfur_audio_source_seek(sulfur_audio_source *source, uint64_t frame);
sulfur_status sulfur_audio_source_read(sulfur_audio_source *source, const sulfur_audio_buffer_view *destination,
                                       size_t *frames_read);

typedef struct sulfur_audio_sound sulfur_audio_sound;

typedef enum sulfur_audio_sound_state {
    SULFUR_AUDIO_SOUND_STOPPED = 1,
    SULFUR_AUDIO_SOUND_SCHEDULED,
    SULFUR_AUDIO_SOUND_PLAYING,
    SULFUR_AUDIO_SOUND_PAUSED,
} sulfur_audio_sound_state;

typedef struct sulfur_audio_sound_status {
    sulfur_audio_sound_state state;
    uint64_t frame;
    uint64_t played_frames;
    uint64_t duration_frames;
    uint64_t starved_frames;
    bool ended;
} sulfur_audio_sound_status;

typedef enum sulfur_audio_sound_event_type {
    SULFUR_AUDIO_SOUND_EVENT_STARTED = 1,
    SULFUR_AUDIO_SOUND_EVENT_PAUSED,
    SULFUR_AUDIO_SOUND_EVENT_RESUMED,
    SULFUR_AUDIO_SOUND_EVENT_STOPPED,
    SULFUR_AUDIO_SOUND_EVENT_ENDED,
} sulfur_audio_sound_event_type;

typedef struct sulfur_audio_sound_event {
    sulfur_audio_sound_event_type type;
    uint64_t frame;
} sulfur_audio_sound_event;

enum {
    SULFUR_AUDIO_SOUND_EVENT_CAPACITY = 16,
};

typedef enum sulfur_audio_distance_model {
    SULFUR_AUDIO_DISTANCE_ELLIPSOID,
    SULFUR_AUDIO_DISTANCE_LINEAR,
    SULFUR_AUDIO_DISTANCE_INVERSE,
    SULFUR_AUDIO_DISTANCE_EXPONENTIAL,
    SULFUR_AUDIO_DISTANCE_NONE,
} sulfur_audio_distance_model;

typedef struct sulfur_audio_spatial_profile {
    sulfur_audio_distance_model distance_model;
    double rolloff, cone_inner_angle, cone_outer_angle;
    float cone_outer_gain;
} sulfur_audio_spatial_profile;

bool sulfur_audio_spatial_profile_valid(const sulfur_audio_spatial_profile *profile);

typedef struct sulfur_audio_sound_spatial {
    double position[3];
    double direction[3];
    double min_front;
    double min_back;
    double max_front;
    double max_back;
    bool spatialize;
    sulfur_audio_spatial_profile profile;
} sulfur_audio_sound_spatial;

typedef enum sulfur_audio_sound_parameter {
    SULFUR_AUDIO_SOUND_GAIN = 1,
    SULFUR_AUDIO_SOUND_PITCH,
} sulfur_audio_sound_parameter;

enum {
    SULFUR_AUDIO_SOUND_RAMP_CAPACITY = 4,
};

sulfur_status sulfur_audio_sound_create(const sulfur_audio_resource *resource, sulfur_audio_sound **sound);
sulfur_status sulfur_audio_sound_create_generator(const sulfur_audio_format *format,
                                                  sulfur_audio_generate_function generate, void *user,
                                                  sulfur_audio_sound **sound);
sulfur_status sulfur_audio_sound_create_stream(const sulfur_audio_format *format, size_t queue_frames,
                                               sulfur_audio_sound **sound);
sulfur_status sulfur_audio_sound_get_stream(sulfur_audio_sound *sound, sulfur_audio_source **source);
void sulfur_audio_sound_destroy(sulfur_audio_sound *sound);
sulfur_status sulfur_audio_sound_get_format(const sulfur_audio_sound *sound, sulfur_audio_format *format);

sulfur_status sulfur_audio_sound_set_sample_rate(sulfur_audio_sound *sound, uint32_t sample_rate);
sulfur_status sulfur_audio_sound_set_pitch(sulfur_audio_sound *sound, float pitch);
sulfur_status sulfur_audio_sound_set_playback_rate(sulfur_audio_sound *sound, float rate);
sulfur_status sulfur_audio_sound_get_pitch(const sulfur_audio_sound *sound, float *pitch);
sulfur_status sulfur_audio_sound_set_looping(sulfur_audio_sound *sound, bool looping);
sulfur_status sulfur_audio_sound_set_loop_region(sulfur_audio_sound *sound, uint64_t first, uint64_t end);
sulfur_status sulfur_audio_sound_set_gain(sulfur_audio_sound *sound, float gain);
sulfur_status sulfur_audio_sound_get_gain(const sulfur_audio_sound *sound, float *gain);
sulfur_status sulfur_audio_sound_set_spatial(sulfur_audio_sound *sound, const sulfur_audio_sound_spatial *spatial);
sulfur_status sulfur_audio_sound_get_spatial(const sulfur_audio_sound *sound, sulfur_audio_sound_spatial *spatial);
sulfur_status sulfur_audio_sound_ramp(sulfur_audio_sound *sound, sulfur_audio_sound_parameter parameter, float value,
                                      uint64_t frame, uint64_t frames);
sulfur_status sulfur_audio_sound_ramp_spatial(sulfur_audio_sound *sound, const sulfur_audio_sound_spatial *spatial,
                                              uint64_t frame, uint64_t frames);

sulfur_status sulfur_audio_sound_start(sulfur_audio_sound *sound, uint64_t frame);
sulfur_status sulfur_audio_sound_stop(sulfur_audio_sound *sound, uint64_t frame);
sulfur_status sulfur_audio_sound_pause(sulfur_audio_sound *sound, uint64_t frame);
sulfur_status sulfur_audio_sound_seek(sulfur_audio_sound *sound, uint64_t source_frame);
sulfur_status sulfur_audio_sound_resume(sulfur_audio_sound *sound, uint64_t frame);
sulfur_status sulfur_audio_sound_get_status(const sulfur_audio_sound *sound, sulfur_audio_sound_status *status);
sulfur_status sulfur_audio_sound_poll_event(sulfur_audio_sound *sound, sulfur_audio_sound_event *event,
                                            bool *available);

sulfur_status sulfur_audio_sound_render(sulfur_audio_sound *sound, uint64_t frame,
                                        const sulfur_audio_buffer_view *destination);
sulfur_status sulfur_audio_sound_mix(sulfur_audio_sound *sound, uint64_t frame,
                                     const sulfur_audio_buffer_view *destination);

typedef struct sulfur_audio_polar {
    double azimuth_degrees;
    double elevation_degrees;
    double distance;
} sulfur_audio_polar;

typedef enum sulfur_audio_standard_layout {
    SULFUR_AUDIO_LAYOUT_MONO = 1,
    SULFUR_AUDIO_LAYOUT_STEREO,
    SULFUR_AUDIO_LAYOUT_3_1_2,
    SULFUR_AUDIO_LAYOUT_5_1,
    SULFUR_AUDIO_LAYOUT_5_1_2,
    SULFUR_AUDIO_LAYOUT_5_1_4,
    SULFUR_AUDIO_LAYOUT_7_1,
    SULFUR_AUDIO_LAYOUT_7_1_2,
    SULFUR_AUDIO_LAYOUT_7_1_4,
    SULFUR_AUDIO_LAYOUT_9_1_6,
    SULFUR_AUDIO_LAYOUT_7_1_5_4,
    SULFUR_AUDIO_LAYOUT_22_2,
} sulfur_audio_standard_layout;

typedef struct sulfur_audio_speaker {
    sulfur_audio_channel channel;
    double azimuth_degrees;
    double elevation_degrees;
} sulfur_audio_speaker;

typedef struct sulfur_audio_layout {
    uint32_t speaker_count;
    sulfur_audio_speaker speakers[SULFUR_AUDIO_MAX_CHANNELS];
} sulfur_audio_layout;

sulfur_status sulfur_audio_layout_get_standard(sulfur_audio_standard_layout standard, sulfur_audio_layout *layout);
sulfur_status sulfur_audio_layout_from_format(const sulfur_audio_format *format, sulfur_audio_layout *layout);
sulfur_status sulfur_audio_layout_validate(const sulfur_audio_layout *layout);
bool sulfur_audio_layout_is_low_frequency(const sulfur_audio_speaker *speaker);
sulfur_status sulfur_audio_layout_fill_format(const sulfur_audio_layout *layout, sulfur_audio_format *format);
sulfur_status sulfur_audio_layout_pan(const sulfur_audio_layout *layout, double azimuth_degrees,
                                      double elevation_degrees, float gains[SULFUR_AUDIO_MAX_CHANNELS]);
sulfur_status sulfur_audio_layout_pan_position(const sulfur_audio_layout *layout, const sulfur_audio_polar *position,
                                               float gains[SULFUR_AUDIO_MAX_CHANNELS]);

typedef struct sulfur_audio_listener {
    sulfur_vec3d position;
    sulfur_quatd orientation;
    double loudspeaker_distance;
} sulfur_audio_listener;

sulfur_audio_listener sulfur_audio_listener_default(void);
sulfur_status sulfur_audio_listener_validate(const sulfur_audio_listener *listener);
sulfur_status sulfur_audio_listener_locate(const sulfur_audio_listener *listener, sulfur_vec3d point,
                                           sulfur_audio_polar *polar);
sulfur_status sulfur_audio_listener_attenuation(const sulfur_audio_listener *listener,
                                                const sulfur_audio_sound_spatial *spatial, float *gain);

typedef enum sulfur_audio_element_kind {
    SULFUR_AUDIO_ELEMENT_CHANNEL_BASED = 1,
    SULFUR_AUDIO_ELEMENT_OBJECT_BASED,
    SULFUR_AUDIO_ELEMENT_SCENE_BASED,
} sulfur_audio_element_kind;

typedef struct sulfur_audio_element sulfur_audio_element;

sulfur_status sulfur_audio_element_create_channel_based(sulfur_audio_sound *sound, sulfur_audio_element **element);
sulfur_status sulfur_audio_element_create_spatial_channels(sulfur_audio_sound *sound, sulfur_audio_element **element);
sulfur_status sulfur_audio_element_create_object_based(sulfur_audio_sound *sound, sulfur_audio_element **element);
void sulfur_audio_element_destroy(sulfur_audio_element *element);
sulfur_status sulfur_audio_element_get_kind(const sulfur_audio_element *element, sulfur_audio_element_kind *kind);
sulfur_status sulfur_audio_element_get_sound(const sulfur_audio_element *element, sulfur_audio_sound **sound);
sulfur_status sulfur_audio_element_set_gain(sulfur_audio_element *element, float gain);
sulfur_status sulfur_audio_element_get_gain(const sulfur_audio_element *element, float *gain);
typedef size_t (*sulfur_audio_object_position_function)(void *user, uint64_t frame, size_t frames,
                                                  sulfur_audio_polar *position);
sulfur_status sulfur_audio_element_set_position_provider(sulfur_audio_element *element,
    sulfur_audio_object_position_function provider, void *user);

sulfur_status sulfur_audio_element_set_position(sulfur_audio_element *element, const sulfur_audio_polar *position);
sulfur_status sulfur_audio_element_get_position(const sulfur_audio_element *element, sulfur_audio_polar *position);
sulfur_status sulfur_audio_element_set_follows_sound(sulfur_audio_element *element, bool follows_sound);
sulfur_status sulfur_audio_element_get_follows_sound(const sulfur_audio_element *element, bool *follows_sound);

typedef struct sulfur_audio_renderer sulfur_audio_renderer;
typedef struct sulfur_audio_gain_bus sulfur_audio_gain_bus;

sulfur_status sulfur_audio_renderer_create(const sulfur_audio_layout *layout, uint32_t sample_rate,
                                           size_t element_capacity, sulfur_audio_renderer **renderer);
void sulfur_audio_renderer_destroy(sulfur_audio_renderer *renderer);
sulfur_status sulfur_audio_renderer_get_layout(const sulfur_audio_renderer *renderer, sulfur_audio_layout *layout);
sulfur_status sulfur_audio_renderer_set_output_gain(sulfur_audio_renderer *renderer, float gain);
sulfur_status sulfur_audio_renderer_get_output_gain(const sulfur_audio_renderer *renderer, float *gain);
sulfur_status sulfur_audio_renderer_set_listener(sulfur_audio_renderer *renderer, const sulfur_audio_listener *listener);
sulfur_status sulfur_audio_renderer_get_listener(const sulfur_audio_renderer *renderer, sulfur_audio_listener *listener);
sulfur_status sulfur_audio_renderer_add(sulfur_audio_renderer *renderer, sulfur_audio_element *element);
sulfur_status sulfur_audio_renderer_remove(sulfur_audio_renderer *renderer, sulfur_audio_element *element);
sulfur_status sulfur_audio_renderer_create_gain_bus(sulfur_audio_renderer *renderer, sulfur_audio_gain_bus **bus);
sulfur_status sulfur_audio_renderer_remove_gain_bus(sulfur_audio_renderer *renderer, sulfur_audio_gain_bus *bus);
sulfur_status sulfur_audio_renderer_set_gain_bus_gain(sulfur_audio_renderer *renderer, sulfur_audio_gain_bus *bus,
    float gain);
sulfur_status sulfur_audio_renderer_get_gain_bus_gain(const sulfur_audio_renderer *renderer,
    const sulfur_audio_gain_bus *bus, float *gain);
bool sulfur_audio_renderer_has_gain_bus(const sulfur_audio_renderer *renderer, const sulfur_audio_gain_bus *bus);
sulfur_status sulfur_audio_renderer_set_element_gain_bus(sulfur_audio_renderer *renderer, sulfur_audio_element *element,
    sulfur_audio_gain_bus *bus);
sulfur_status sulfur_audio_renderer_element_capacity(const sulfur_audio_renderer *renderer, size_t *capacity);
sulfur_status sulfur_audio_renderer_element_count(const sulfur_audio_renderer *renderer, size_t *count);
sulfur_status sulfur_audio_renderer_render(sulfur_audio_renderer *renderer, uint64_t frame,
                                           const sulfur_audio_buffer_view *destination);
sulfur_status sulfur_audio_renderer_render_accelerated(sulfur_audio_renderer *renderer, const sulfur_math_executor *executor,
                                                       uint64_t frame, const sulfur_audio_buffer_view *destination);

typedef struct sulfur_audio_renderer_group sulfur_audio_renderer_group;

sulfur_status sulfur_audio_renderer_group_create(size_t renderer_capacity, size_t element_capacity,
                                                 sulfur_audio_renderer_group **group);
void sulfur_audio_renderer_group_destroy(sulfur_audio_renderer_group *group);
sulfur_status sulfur_audio_renderer_group_add(sulfur_audio_renderer_group *group, sulfur_audio_renderer *renderer);
sulfur_status sulfur_audio_renderer_group_remove(sulfur_audio_renderer_group *group, sulfur_audio_renderer *renderer);
sulfur_status sulfur_audio_renderer_group_count(const sulfur_audio_renderer_group *group, size_t *count);
sulfur_status sulfur_audio_renderer_group_render(sulfur_audio_renderer_group *group, uint64_t frame,
                                                 const sulfur_audio_buffer_view *destinations);

typedef struct sulfur_audio_motion {
    double speed_of_sound;
    double doppler_factor;
    double max_delay_seconds;
} sulfur_audio_motion;

sulfur_audio_motion sulfur_audio_motion_default(void);
sulfur_status sulfur_audio_renderer_enable_motion(sulfur_audio_renderer *renderer, const sulfur_audio_motion *motion);
sulfur_status sulfur_audio_renderer_disable_motion(sulfur_audio_renderer *renderer);
sulfur_status sulfur_audio_renderer_get_motion(const sulfur_audio_renderer *renderer, sulfur_audio_motion *motion,
                                               bool *enabled);

sulfur_status sulfur_audio_renderer_set_element_motion(sulfur_audio_renderer *renderer,
                                                        const sulfur_audio_element *element, bool enabled);

typedef struct sulfur_audio_synth sulfur_audio_synth;

sulfur_status sulfur_audio_synth_create(const sulfur_audio_format *format, size_t voice_count, size_t event_capacity,
                                        sulfur_audio_synth **synth);
void sulfur_audio_synth_destroy(sulfur_audio_synth *synth);
sulfur_status sulfur_audio_synth_reset(sulfur_audio_synth *synth);
sulfur_status sulfur_audio_synth_send(sulfur_audio_synth *synth, uint64_t frame, uint8_t status, uint8_t data1,
                                      uint8_t data2);
sulfur_status sulfur_audio_synth_advance(sulfur_audio_synth *synth, uint64_t frame);
sulfur_status sulfur_audio_synth_render(sulfur_audio_synth *synth, uint64_t frame,
                                        const sulfur_audio_buffer_view *destination);
sulfur_status sulfur_audio_synth_generate(void *synth, uint64_t frame, const sulfur_audio_buffer_view *destination,
                                          size_t *frames_generated);
sulfur_status sulfur_audio_synth_active_voices(const sulfur_audio_synth *synth, size_t *count);

typedef struct sulfur_audio_mixer sulfur_audio_mixer;

sulfur_status sulfur_audio_mixer_create(const sulfur_audio_format *format, size_t sound_capacity,
                                        sulfur_audio_mixer **mixer);
void sulfur_audio_mixer_destroy(sulfur_audio_mixer *mixer);
sulfur_status sulfur_audio_mixer_add(sulfur_audio_mixer *mixer, sulfur_audio_sound *sound);
sulfur_status sulfur_audio_mixer_remove(sulfur_audio_mixer *mixer, sulfur_audio_sound *sound);
sulfur_status sulfur_audio_mixer_sound_count(const sulfur_audio_mixer *mixer, size_t *count);
sulfur_status sulfur_audio_mixer_set_gain(sulfur_audio_mixer *mixer, float gain);
sulfur_status sulfur_audio_mixer_set_acceleration(sulfur_audio_mixer *mixer, const sulfur_math_executor *executor);
sulfur_status sulfur_audio_mixer_render(sulfur_audio_mixer *mixer, uint64_t frame,
                                        const sulfur_audio_buffer_view *destination);

typedef struct sulfur_audio_destination sulfur_audio_destination;

typedef sulfur_status (*sulfur_audio_destination_write_function)(void *user, uint64_t frame,
                                                           const sulfur_audio_buffer_view *samples);

sulfur_status sulfur_audio_destination_create_stream(sulfur_audio_stream *stream, size_t block_frames,
                                                     sulfur_audio_destination **destination);
sulfur_status sulfur_audio_destination_create_buffer(const sulfur_audio_buffer_view *buffer,
                                                     sulfur_audio_destination **destination);
sulfur_status sulfur_audio_destination_create_callback(const sulfur_audio_format *format, size_t block_frames,
                                                       sulfur_audio_destination_write_function write, void *user,
                                                       sulfur_audio_destination **destination);
void sulfur_audio_destination_destroy(sulfur_audio_destination *destination);
sulfur_status sulfur_audio_destination_get_format(const sulfur_audio_destination *destination,
                                                  sulfur_audio_format *format);
sulfur_status sulfur_audio_destination_writable(const sulfur_audio_destination *destination, uint64_t *frame,
                                                size_t *frames);
sulfur_status sulfur_audio_mixer_render_to(sulfur_audio_mixer *mixer, sulfur_audio_destination *destination,
                                           size_t max_frames, size_t *frames_rendered);
sulfur_status sulfur_audio_mixer_service_stream(sulfur_audio_mixer *mixer, sulfur_audio_destination *destination,
                                                size_t target_frames, size_t native_below_frames,
                                                size_t *frames_rendered);
sulfur_status sulfur_audio_renderer_render_to(sulfur_audio_renderer *renderer, sulfur_audio_destination *destination,
    size_t max_frames, size_t *frames_rendered);
sulfur_status sulfur_audio_renderer_service_stream(sulfur_audio_renderer *renderer, sulfur_audio_destination *destination,
    size_t target_frames, size_t *frames_rendered);

sulfur_status sulfur_audio_context_create(sulfur_audio_context **context);
void sulfur_audio_context_destroy(sulfur_audio_context *context);
sulfur_status sulfur_audio_backend_initialize(sulfur_audio_context *context,
                                               const sulfur_audio_backend *backend);
sulfur_status sulfur_audio_backend_shutdown(sulfur_audio_context *context);
const sulfur_audio_backend *sulfur_audio_context_backend(const sulfur_audio_context *context);

sulfur_status sulfur_audio_device_refresh(sulfur_audio_context *context);
sulfur_status sulfur_audio_device_count(const sulfur_audio_context *context, size_t *count);
sulfur_status sulfur_audio_device_at(const sulfur_audio_context *context, size_t index,
                                     sulfur_audio_device_information *info);
sulfur_status sulfur_audio_device_get(const sulfur_audio_context *context,
                                      sulfur_audio_device_id device_id,
                                      sulfur_audio_device_information *info);
sulfur_status sulfur_audio_device_poll_event(sulfur_audio_context *context, sulfur_audio_device_event *event,
                                             bool *available);

sulfur_status sulfur_audio_playback_create(sulfur_audio_context *context,
                                           const sulfur_audio_playback_description *desc,
                                           sulfur_audio_stream **stream);
sulfur_status sulfur_audio_capture_create(sulfur_audio_context *context, const sulfur_audio_capture_description *desc,
                                          sulfur_audio_stream **stream);
void sulfur_audio_stream_destroy(sulfur_audio_stream *stream);
sulfur_status sulfur_audio_stream_start(sulfur_audio_stream *stream);
sulfur_status sulfur_audio_stream_stop(sulfur_audio_stream *stream);
sulfur_status sulfur_audio_stream_get_format(const sulfur_audio_stream *stream,
                                             sulfur_audio_format *format);
sulfur_status sulfur_audio_stream_get_state(const sulfur_audio_stream *stream, sulfur_audio_stream_state *state);
sulfur_status sulfur_audio_stream_get_device(const sulfur_audio_stream *stream, sulfur_audio_device_id *device);
sulfur_status sulfur_audio_stream_reconnect(sulfur_audio_stream *stream, sulfur_audio_device_id device);

sulfur_status sulfur_audio_playback_set_gain(sulfur_audio_stream *stream, float gain);
sulfur_status sulfur_audio_stream_writable(const sulfur_audio_stream *stream, size_t *frames);
sulfur_status sulfur_audio_stream_write(sulfur_audio_stream *stream,
                                        const sulfur_audio_buffer_view *source, size_t *frames_written);

sulfur_status sulfur_audio_stream_readable(const sulfur_audio_stream *stream, size_t *frames);
sulfur_status sulfur_audio_stream_read(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *destination,
                                       size_t *frames_read);

sulfur_status sulfur_audio_stream_write_at(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *source,
                                           uint64_t frame, size_t *frames_consumed);

sulfur_status sulfur_audio_stream_get_clock(const sulfur_audio_stream *stream, sulfur_audio_clock *clock);
sulfur_status sulfur_audio_clock_frame_at(const sulfur_audio_clock *clock, uint64_t monotonic_nanoseconds,
                                          uint64_t *frame);
sulfur_status sulfur_audio_clock_time_at(const sulfur_audio_clock *clock, uint64_t frame,
                                         uint64_t *monotonic_nanoseconds);
sulfur_status sulfur_audio_video_sync(const sulfur_audio_clock *clock, uint64_t audio_anchor_frame,
                                      uint64_t media_anchor_nanoseconds, uint64_t video_pts_nanoseconds, uint64_t video_duration_nanoseconds,
                                      uint64_t now_nanoseconds, sulfur_audio_video_sync_result *result);

const sulfur_audio_backend *sulfur_audio_offline_backend(void);

sulfur_status sulfur_audio_offline_render(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *destination);
sulfur_status sulfur_audio_offline_capture(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *source);

#ifdef __cplusplus
}
#endif

#endif
