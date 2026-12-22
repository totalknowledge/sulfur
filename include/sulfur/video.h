#ifndef SULFUR_VIDEO_H
#define SULFUR_VIDEO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sulfur/status.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sulfur_video_pixel_format {
    SULFUR_VIDEO_RGB8,
    SULFUR_VIDEO_RGBA8,
    SULFUR_VIDEO_I420,
    SULFUR_VIDEO_I422,
    SULFUR_VIDEO_I444,
    SULFUR_VIDEO_NV12,
    SULFUR_VIDEO_I010,
    SULFUR_VIDEO_P010,
    SULFUR_VIDEO_I210,
    SULFUR_VIDEO_I410,
} sulfur_video_pixel_format;

typedef struct sulfur_video_color {
    uint8_t primaries, transfer, matrix, chroma_position;
    bool full_range;
} sulfur_video_color;

typedef struct sulfur_video_frame_description {
    uint32_t width, height;
    sulfur_video_pixel_format format;
    sulfur_video_color color;
    uint64_t timestamp_ns, duration_ns;
} sulfur_video_frame_description;

typedef struct sulfur_video_plane {
    size_t stride, rows;
    void *data;
} sulfur_video_plane;

typedef struct sulfur_video_frame sulfur_video_frame;
typedef struct sulfur_video_frame_pool sulfur_video_frame_pool;
typedef void (*sulfur_video_native_release_function)(void *native);

typedef struct sulfur_video_capture_source {
    sulfur_status (*capture)(void *context, void *target, sulfur_video_frame *frame);
    void *context, *target;
} sulfur_video_capture_source;

sulfur_status sulfur_video_frame_layout(const sulfur_video_frame_description *desc, sulfur_video_plane planes[3],
    size_t *plane_count, size_t *bytes);
sulfur_status sulfur_video_frame_create(const sulfur_video_frame_description *desc, size_t max_bytes,
    sulfur_video_frame **frame);
sulfur_status sulfur_video_frame_wrap_native(const sulfur_video_frame_description *desc, void *native,
    sulfur_video_native_release_function release, sulfur_video_frame **frame);
bool sulfur_video_frame_retain(sulfur_video_frame *frame);
void sulfur_video_frame_release(sulfur_video_frame *frame);
const sulfur_video_frame_description *sulfur_video_frame_get_description(const sulfur_video_frame *frame);
void *sulfur_video_frame_native(const sulfur_video_frame *frame);
size_t sulfur_video_frame_planes(const sulfur_video_frame *frame, sulfur_video_plane planes[3]);

sulfur_status sulfur_video_frame_pool_create(size_t capacity, size_t max_bytes, sulfur_video_frame_pool **pool);
sulfur_status sulfur_video_frame_pool_acquire(sulfur_video_frame_pool *pool, const sulfur_video_frame_description *desc,
    sulfur_video_frame **frame);
sulfur_status sulfur_video_frame_pool_destroy(sulfur_video_frame_pool *pool);

typedef enum sulfur_video_codec { SULFUR_VIDEO_CODEC_AV1 = 1 } sulfur_video_codec;
typedef enum sulfur_video_rate_control {
    SULFUR_VIDEO_RATE_QUALITY,
    SULFUR_VIDEO_RATE_VBR,
    SULFUR_VIDEO_RATE_CBR,
    SULFUR_VIDEO_RATE_LOSSLESS,
} sulfur_video_rate_control;

typedef struct sulfur_video_codec_configuration {
    sulfur_video_codec codec;
    sulfur_video_frame_description frame;
    sulfur_video_rate_control rate_control;
    uint32_t fps_numerator, fps_denominator, bitrate_kbps, keyframe_interval, threads;
    uint32_t quality, speed, max_width, max_height;
    size_t max_packet_bytes, max_frame_bytes;
} sulfur_video_codec_configuration;

typedef struct sulfur_video_packet {
    const void *data;
    size_t size;
    uint64_t timestamp_ns, duration_ns;
    bool keyframe;
} sulfur_video_packet;

typedef struct sulfur_video_backend {
    const char *name;
    bool hardware;
    sulfur_status (*open)(void *user, bool encode, const sulfur_video_codec_configuration *config, void **state);
    void (*close)(void *state);
    sulfur_status (*submit_frame)(void *state, const sulfur_video_frame *frame);
    sulfur_status (*receive_packet)(void *state, sulfur_video_packet *packet);
    sulfur_status (*submit_packet)(void *state, const sulfur_video_packet *packet);
    sulfur_status (*receive_frame)(void *state, sulfur_video_frame **frame);
    sulfur_status (*drain)(void *state);
    sulfur_status (*reset)(void *state);
    void *user;
    sulfur_status (*configuration)(void *state, void *data, size_t capacity, size_t *size);
} sulfur_video_backend;

typedef struct sulfur_video_context sulfur_video_context;
typedef struct sulfur_video_encoder sulfur_video_encoder;
typedef struct sulfur_video_decoder sulfur_video_decoder;

void sulfur_video_codec_configuration_default(sulfur_video_codec_configuration *config);
sulfur_status sulfur_video_context_create(size_t max_backends, sulfur_video_context **context);
void sulfur_video_context_destroy(sulfur_video_context *context);
sulfur_status sulfur_video_context_register(sulfur_video_context *context, const sulfur_video_backend *backend);
const sulfur_video_backend *sulfur_video_context_backend(const sulfur_video_context *context, size_t index);

sulfur_status sulfur_video_encoder_create(const sulfur_video_context *context, const sulfur_video_codec_configuration *config,
    const char *preferred_backend, bool allow_fallback, sulfur_video_encoder **encoder);
sulfur_status sulfur_video_decoder_create(const sulfur_video_context *context, const sulfur_video_codec_configuration *config,
    const char *preferred_backend, bool allow_fallback, sulfur_video_decoder **decoder);
void sulfur_video_encoder_destroy(sulfur_video_encoder *encoder);
void sulfur_video_decoder_destroy(sulfur_video_decoder *decoder);
const char *sulfur_video_encoder_backend(const sulfur_video_encoder *encoder);
const char *sulfur_video_decoder_backend(const sulfur_video_decoder *decoder);
sulfur_status sulfur_video_encoder_configuration(sulfur_video_encoder *encoder, void *data, size_t capacity, size_t *size);
sulfur_status sulfur_video_encoder_submit(sulfur_video_encoder *encoder, const sulfur_video_frame *frame);
sulfur_status sulfur_video_encoder_receive(sulfur_video_encoder *encoder, sulfur_video_packet *packet);
sulfur_status sulfur_video_encoder_drain(sulfur_video_encoder *encoder);
sulfur_status sulfur_video_decoder_submit(sulfur_video_decoder *decoder, const sulfur_video_packet *packet);
sulfur_status sulfur_video_decoder_receive(sulfur_video_decoder *decoder, sulfur_video_frame **frame);
sulfur_status sulfur_video_decoder_drain(sulfur_video_decoder *decoder);
sulfur_status sulfur_video_decoder_reset(sulfur_video_decoder *decoder);

#ifdef __cplusplus
}
#endif

#endif
