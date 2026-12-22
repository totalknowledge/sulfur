#define _POSIX_C_SOURCE 200809L

#include "platform/platform_internal.h"
#ifndef _WIN32
#include <unistd.h>
#endif
#include <sulfur/format/video/av1.h>
#include <sulfur/format/video/recording.h>
#include <sulfur/format/video/webm.h>
#include <sulfur/graphics_video.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { width = 160, height = 96, samples_per_frame = 800, frame_count = 30 };

#define TRY(operation) do { \
    status = (operation); \
    if (status != SULFUR_STATUS_SUCCESS) { \
        fprintf(stderr, "%s: %s\n", #operation, sulfur_status_string(status)); \
        goto cleanup; \
    } \
} while (false)

typedef struct timings {
    double capture, record, decode, upload, present;
} timings;

static double seconds(void)
{
    struct timespec time;
    if (sulfur_monotonic_time(&time)) {
        return 0;
    }
    return (double)time.tv_sec + (double)time.tv_nsec / 1000000000.0;
}

static sulfur_status render(sulfur_graphics_target *target, unsigned index)
{
    sulfur_status status = sulfur_graphics_begin(target, width, height, 1);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_clear(target, (sulfur_graphics_color){0.01f, 0.025f, 0.05f, 1});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 0, 68, width, 28, (sulfur_graphics_color){0.02f, 0.17f, 0.23f, 1});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const float x = 7 + (width - 44) * (float)index / (frame_count - 1);
        const float y = 35 - 20 * sinf((float)index * 3.14159265f / (frame_count - 1));
        status = sulfur_graphics_fill_ellipse(target, x, y, 35, 35, (sulfur_graphics_color){0.95f, 0.25f, 0.04f, 1});
    }
    const sulfur_status end = sulfur_graphics_end(target);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status verify(const char *path, sulfur_graphics_video *graphics_video, sulfur_graphics_target *target,
    sulfur_graphics_context *graphics, sulfur_video_context *context, const sulfur_video_recording_configuration *config, bool benchmark, timings *measured)
{
    sulfur_webm_reader *reader = NULL;
    sulfur_webm_video_stream *stream = NULL;
    sulfur_video_frame *frame = NULL;
    sulfur_graphics_geometry *geometry = NULL;
    sulfur_status status;
    const float positions[] = {0, 0, width, 0, width, height, 0, height};
    const float uvs[] = {0, 0, 1, 0, 1, 1, 0, 1};
    const uint32_t triangles[] = {0, 1, 2, 0, 2, 3};
    sulfur_graphics_geometry_description quad = {
        .positions = positions, .position_components = 2, .vertex_count = 4, .texcoords = uvs,
        .indices = triangles, .index_count = 6, .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    TRY(sulfur_graphics_geometry_create(graphics, &quad, &geometry));
    TRY(sulfur_webm_reader_open_file(path, &config->limits, &reader));
    const sulfur_webm_information *info = sulfur_webm_reader_information(reader);
    if (info->duration_ns != 500000000 || info->track_count != 2) {
        status = SULFUR_STATUS_INVALID_PROGRAM;
        goto cleanup;
    }
    TRY(sulfur_webm_video_stream_create(reader, 1, context, &config->video, NULL, true, &stream));
    unsigned frames = 0;
    uint8_t first[width * height * 4], last[sizeof(first)];
    sulfur_graphics_texture *texture = NULL;
    unsigned presented = 0;
    for (;;) {
        bool eof;
        const double decode_start = seconds();
        status = sulfur_webm_video_stream_read(stream, 8, &frame, &eof);
        measured->decode += seconds() - decode_start;
        if (status == SULFUR_STATUS_RESOURCE_BUSY) {
            continue;
        }
        TRY(status);
        if (eof) {
            break;
        }
        if (benchmark || frames == 0 || frames == frame_count - 1) {
            const double upload_start = seconds();
            TRY(sulfur_graphics_video_update(graphics_video, frame));
            measured->upload += seconds() - upload_start;
            sulfur_graphics_texture *current = sulfur_graphics_video_texture(graphics_video);
            if (!current || (texture && texture != current)) {
                status = SULFUR_STATUS_INVALID_PROGRAM;
                goto cleanup;
            }
            texture = current;
            const double present_start = seconds();
            TRY(sulfur_graphics_begin(target, width, height, 1));
            TRY(sulfur_graphics_draw_textured(target, geometry, texture, NULL, SULFUR_GRAPHICS_FILTER_NEAREST,
                (sulfur_graphics_color){1, 1, 1, 1}));
            TRY(sulfur_graphics_end(target));
            TRY(sulfur_graphics_target_wait(target));
            measured->present += seconds() - present_start;
            ++presented;
            if (frames == 0 || frames == frame_count - 1) {
                TRY(sulfur_graphics_target_read_rgba8(target, frames == 0 ? first : last, sizeof(first)));
            }
        }
        sulfur_video_frame_release(frame);
        frame = NULL;
        ++frames;
    }
    if (benchmark && presented) {
        printf("WebM read + AV1 decode: %.3f ms/frame\n", measured->decode * 1000 / frames);
        printf("YUV to RGB conversion + upload: %.3f ms/frame\n", measured->upload * 1000 / presented);
        printf("Texture draw + GPU completion: %.3f ms/frame\n", measured->present * 1000 / presented);
    }
    const size_t left = (52 * width + 24) * 4, right = (52 * width + 140) * 4;
    if (frames != frame_count || first[left] < 180 || last[right] < 180 || last[left] >= 100 || first[right] >= 100) {
        status = SULFUR_STATUS_INVALID_PROGRAM;
    }
cleanup:
    sulfur_video_frame_release(frame);
    sulfur_graphics_geometry_release(geometry);
    sulfur_webm_video_stream_destroy(stream);
    sulfur_webm_reader_destroy(reader);
    return status;
}

int main(int argc, char **argv)
{
    char temporary[4096];
    const bool benchmark = argc == 3 && !strcmp(argv[2], "--benchmark");
    const char *output = argc == 2 || benchmark ? argv[1] : NULL;
    const char *test_dir = getenv("TEST_TMPDIR");
    const bool test = !output && test_dir;
    if (test) {
        int length = snprintf(temporary, sizeof(temporary), "%s/cinematic.webm", test_dir);
        if (length < 0 || (size_t)length >= sizeof(temporary)) {
            return EXIT_FAILURE;
        }
        output = temporary;
    }
    if (!output) {
        fprintf(stderr, "Usage: %s OUTPUT.webm [--benchmark]\n", argv[0]);
        return EXIT_FAILURE;
    }
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_video *graphics_video = NULL;
    sulfur_audio_context *audio = NULL;
    sulfur_audio_stream *stream = NULL;
    sulfur_video_context *context = NULL;
    sulfur_video_recording *recording = NULL;
    sulfur_video_frame *frame = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, width, height, &target);
    }
    if (status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION || status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
        status == SULFUR_STATUS_UNSUPPORTED || status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION) {
        fprintf(stderr, "Offscreen Vulkan unavailable: %s\n", sulfur_status_string(status));
        if (graphics) {
            sulfur_graphics_context_destroy(graphics);
        }
        return test ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    TRY(status);
    TRY(sulfur_graphics_video_create(graphics, width, height, &graphics_video));
    TRY(sulfur_audio_context_create(&audio));
    TRY(sulfur_audio_backend_initialize(audio, sulfur_audio_offline_backend()));
    const sulfur_audio_playback_description playback = {
        .format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32, .layout = SULFUR_AUDIO_INTERLEAVED,
            .sample_rate = 48000, .channel_count = 1, .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},
        .queue_frames = 2048,
    };
    TRY(sulfur_audio_playback_create(audio, &playback, &stream));
    TRY(sulfur_audio_stream_start(stream));
    TRY(sulfur_video_context_create(1, &context));
    TRY(sulfur_video_context_register(context, sulfur_video_av1_software_backend()));
    sulfur_video_recording_configuration config;
    sulfur_video_recording_configuration_default(&config);
    config.video.frame.width = width;
    config.video.frame.height = height;
    config.video.frame.color = (sulfur_video_color){1, 1, 1, 0, false};
    config.video.fps_numerator = 60;
    config.video.keyframe_interval = 15;
    config.audio = playback.format;
    TRY(sulfur_video_recording_open(context, &config, output, &recording));

    timings measured = {0};
    const double recording_start = seconds();
    float tone[samples_per_frame], rendered[samples_per_frame];
    sulfur_audio_buffer_view input = {.format = playback.format, .planes = {tone}, .frames = samples_per_frame};
    sulfur_audio_buffer_view pcm = {.format = playback.format, .planes = {rendered}, .frames = samples_per_frame};
    for (uint64_t index = 0; index < frame_count; ++index) {
        sulfur_video_frame_description desc = config.video.frame;
        desc.timestamp_ns = index * 1000000000ULL / 60;
        desc.duration_ns = (index + 1) * 1000000000ULL / 60 - desc.timestamp_ns;
        TRY(render(target, (unsigned)index));
        TRY(sulfur_video_frame_create(&desc, config.video.max_frame_bytes, &frame));
        const double capture_start = seconds();
        TRY(sulfur_graphics_video_capture(graphics_video, target, frame));
        measured.capture += seconds() - capture_start;
        const double encode_start = seconds();
        TRY(sulfur_video_recording_submit_frame(recording, frame));
        measured.record += seconds() - encode_start;
        sulfur_video_frame_release(frame);
        frame = NULL;
        for (size_t sample = 0; sample < samples_per_frame; ++sample) {
            const uint64_t position = index * samples_per_frame + sample;
            tone[sample] = 0.14f * sinf((float)(position % 4800) * 6.28318531f * 440 / 48000);
        }
        size_t written;
        TRY(sulfur_audio_stream_write_at(stream, &input, index * samples_per_frame, &written));
        if (written != samples_per_frame) {
            status = SULFUR_STATUS_TRANSFER_FAILED;
            goto cleanup;
        }
        TRY(sulfur_audio_offline_render(stream, &pcm));
        TRY(sulfur_video_recording_submit_audio(recording, &pcm));
    }
    TRY(sulfur_video_recording_finalize(recording));
    const double recording_time = seconds() - recording_start;
    if (benchmark) {
        printf("Offscreen readback + RGB to YUV conversion: %.3f ms/frame\n", measured.capture * 1000 / frame_count);
        printf("AV1 encode + packet queue: %.3f ms/frame\n", measured.record * 1000 / frame_count);
        printf("Complete recording: %.2f frames/s\n", frame_count / recording_time);
    }
    TRY(verify(output, graphics_video, target, graphics, context, &config, benchmark, &measured));
    printf("Recorded and verified %u frames at 60 FPS in %s\n", frame_count, output);
cleanup:
    sulfur_video_frame_release(frame);
    sulfur_video_recording_destroy(recording);
    sulfur_video_context_destroy(context);
    sulfur_audio_stream_destroy(stream);
    sulfur_audio_context_destroy(audio);
    sulfur_graphics_video_destroy(graphics_video);
    sulfur_graphics_target_destroy(target);
    if (graphics) {
        sulfur_graphics_context_destroy(graphics);
    }
    if (test) {
        unlink(output);
    }
    return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
}
