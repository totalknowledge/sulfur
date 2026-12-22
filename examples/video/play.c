#define _POSIX_C_SOURCE 200809L

#include "platform/platform_internal.h"
#include <sulfur/graphics_video.h>
#include <sulfur/video_playback.h>
#include <sulfur/window.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define TRY(operation) do { \
    status = (operation); \
    if (status != SULFUR_STATUS_SUCCESS) { \
        fprintf(stderr, "%s: %s\n", #operation, sulfur_status_string(status)); \
        goto cleanup; \
    } \
} while (false)

static uint64_t monotonic_ns(void)
{
    struct timespec time;
    if (sulfur_monotonic_time(&time)) {
        return 0;
    }
    return (uint64_t)time.tv_sec * 1000000000ULL + time.tv_nsec;
}

int main(int argc, char **argv)
{
    unsigned long frame_limit = 0;
    bool spatial = false, muted = false, options_valid = argc >= 2;
    for (int i = 2; i < argc && options_valid; ++i) {
        if (!strcmp(argv[i], "--spatial")) {
            spatial = true;
        } else if (!strcmp(argv[i], "--muted")) {
            muted = true;
        } else if (!strcmp(argv[i], "--frames") && i + 1 < argc) {
            char *end;
            errno = 0;
            frame_limit = strtoul(argv[++i], &end, 10);
            options_valid = !errno && frame_limit && !*end && argv[i][0] != '-';
        } else {
            options_valid = false;
        }
    }
    if (!options_valid) {
        fprintf(stderr, "Usage: %s LOCATION [--frames N] [--spatial] [--muted]\n", argv[0]);
        return EXIT_FAILURE;
    }
    sulfur_video_playback *playback = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_video *video = NULL;
    sulfur_graphics_geometry *screen = NULL;
    sulfur_video_frame *frame = NULL;
    sulfur_status status;
    TRY(sulfur_video_load_with_options(argv[1], &(sulfur_video_load_options){.muted = muted}, &playback));
    const uint64_t duration = sulfur_video_playback_duration(playback);
    if (duration) {
        TRY(sulfur_video_playback_loop(playback, true, 0, duration));
    }
    TRY(sulfur_window_context_create(&windows));
    sulfur_window_configuration config;
    sulfur_window_configuration_default(&config);
    config.title = "Sulfur Video Playback";
    config.width = 960;
    config.height = 540;
    TRY(sulfur_window_create(windows, &config, &window));
    sulfur_graphics_context *graphics;
    sulfur_pane *pane;
    TRY(sulfur_window_context_get_graphics(windows, &graphics));
    TRY(sulfur_window_get_default_pane(window, &pane));
    if (spatial) {
        const float positions[] = {-1, 1, 0, 1, 1, 0, 1, -1, 0, -1, -1, 0};
        const float texcoords[] = {0, 0, 1, 0, 1, 1, 0, 1};
        const uint32_t indices[] = {0, 1, 2, 0, 2, 3};
        const sulfur_graphics_geometry_description screen_desc = {
            .positions = positions, .position_components = 3, .texcoords = texcoords,
            .vertex_count = 4, .indices = indices, .index_count = 6, .topology = SULFUR_GRAPHICS_TRIANGLES,
        };
        TRY(sulfur_graphics_geometry_create(graphics, &screen_desc, &screen));
    }
    TRY(sulfur_video_playback_play(playback, monotonic_ns()));
    const struct timespec delay = {.tv_nsec = 8000000};
    uint32_t width = 0, height = 0;
    for (unsigned long i = 0; !frame_limit || i < frame_limit; ++i) {
        TRY(sulfur_window_poll_events(windows));
        if (sulfur_window_should_close(window)) {
            break;
        }
        TRY(sulfur_video_playback_update(playback, monotonic_ns(), NULL, &frame));
        if (frame) {
            const sulfur_video_frame_description *desc = sulfur_video_frame_get_description(frame);
            if (!video || width != desc->width || height != desc->height) {
                sulfur_graphics_video_destroy(video);
                video = NULL;
                width = desc->width;
                height = desc->height;
                TRY(sulfur_graphics_video_create(graphics, width, height, &video));
            }
            TRY(sulfur_graphics_video_update(video, frame));
            sulfur_video_frame_release(frame);
            frame = NULL;
        }
        sulfur_window_information info;
        TRY(sulfur_window_get_information(window, &info));
        if (!info.minimized && info.logical_width && info.logical_height) {
            sulfur_graphics_target *target;
            TRY(sulfur_window_frame_begin(window, &target));
            TRY(sulfur_pane_frame_begin(pane, &target));
            TRY(sulfur_graphics_clear(target, (sulfur_graphics_color){0, 0, 0, 1}));
            sulfur_graphics_texture *texture = sulfur_graphics_video_texture(video);
            if (texture && screen) {
                const float phase = (float)(i % 800) * 6.28318531f / 800;
                const float ratio = (float)width / height;
                const float scale = fminf(1, 1 / ratio);
                const sulfur_mat4f surface = sulfur_transform_scale_f32((sulfur_vec3f){ratio * scale, scale, 1});
                const sulfur_mat4f model = sulfur_transform_compose_f32(sulfur_transform_rotate_y_f32(sinf(phase) * 0.7f), surface);
                const sulfur_mat4f view = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -2.8f});
                sulfur_mat4f projection;
                TRY(sulfur_transform_perspective_f32(0.9f, (float)info.logical_width / info.logical_height, 0.1f, 10, &projection));
                TRY(sulfur_graphics_draw_spatial_textured(target, screen, texture, NULL,
                    SULFUR_GRAPHICS_FILTER_LINEAR, (sulfur_graphics_color){1, 1, 1, 1}, model, view, projection,
                    (sulfur_graphics_depth_state){.test = true, .write = true}));
            } else if (texture) {
                const float scale = fminf((float)info.logical_width / width, (float)info.logical_height / height);
                const float drawn_width = width * scale, drawn_height = height * scale;
                TRY(sulfur_graphics_draw_masked(target, (info.logical_width - drawn_width) * 0.5f,
                    (info.logical_height - drawn_height) * 0.5f, drawn_width, drawn_height,
                    texture, SULFUR_GRAPHICS_FILTER_LINEAR, NULL, SULFUR_GRAPHICS_FILTER_NEAREST,
                    SULFUR_GRAPHICS_MASK_ALPHA, 1));
            }
            TRY(sulfur_pane_frame_end(pane));
            TRY(sulfur_window_frame_end(window));
            TRY(sulfur_graphics_target_wait(target));
        }
        nanosleep(&delay, NULL);
    }
cleanup:
    sulfur_video_frame_release(frame);
    sulfur_video_playback_destroy(playback);
    sulfur_graphics_geometry_release(screen);
    sulfur_graphics_video_destroy(video);
    sulfur_window_destroy(window);
    sulfur_window_context_destroy(windows);
    return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
}
