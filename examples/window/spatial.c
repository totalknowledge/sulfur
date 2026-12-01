#define _POSIX_C_SOURCE 200809L

#include "tests/integration/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <stdio.h>
#include <time.h>

int main(int argc, char **argv)
{
    uint32_t frames;
    if (!sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: spatial [--frames N]\n", stderr);
        return 2;
    }
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_geometry *cube = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur Spatial";
    config.width = 960U;
    config.height = 600U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &graphics);
    }
    const float positions[8][3] = {
        {-1.0f, -1.0f, -1.0f}, {1.0f, -1.0f, -1.0f},
        {1.0f, 1.0f, -1.0f}, {-1.0f, 1.0f, -1.0f},
        {-1.0f, -1.0f, 1.0f}, {1.0f, -1.0f, 1.0f},
        {1.0f, 1.0f, 1.0f}, {-1.0f, 1.0f, 1.0f},
    };
    const float colors[8][4] = {
        {0.96f, 0.32f, 0.30f, 1.0f}, {0.95f, 0.72f, 0.28f, 1.0f},
        {0.32f, 0.86f, 0.43f, 1.0f}, {0.29f, 0.77f, 0.93f, 1.0f},
        {0.74f, 0.42f, 0.95f, 1.0f}, {0.98f, 0.52f, 0.65f, 1.0f},
        {0.48f, 0.88f, 0.84f, 1.0f}, {0.88f, 0.85f, 0.38f, 1.0f},
    };
    const uint32_t indices[36] = {
        0U, 2U, 1U, 0U, 3U, 2U,
        4U, 5U, 6U, 4U, 6U, 7U,
        0U, 1U, 5U, 0U, 5U, 4U,
        3U, 7U, 6U, 3U, 6U, 2U,
        1U, 2U, 6U, 1U, 6U, 5U,
        0U, 4U, 7U, 0U, 7U, 3U,
    };
    const sulfur_graphics_geometry_desc desc = {
        .positions = &positions[0][0],
        .position_components = 3U,
        .vertex_count = 8U,
        .colors = &colors[0][0],
        .indices = indices,
        .index_count = 36U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &desc, &cube);
    }
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const sulfur_graphics_depth_state depth = {
        .test = true, .write = true,
        .cull = SULFUR_GRAPHICS_CULL_BACK,
        .clockwise_front = true,
    };
    const struct timespec delay = {.tv_nsec = 16000000L};
    float phase = 0.0f;
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("Spatial example: perspective and orthographic views alternate. Close the window to exit.");
    }
    uint32_t presented = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) &&
        (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        sulfur_window_info info;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_info(window, &info);
        }
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.07f, 0.09f, 0.14f, 1.0f});
        }
        sulfur_mat4f projection;
        if (status == SULFUR_STATUS_SUCCESS && target != NULL &&
            info.logical_height != 0U) {
            float aspect = (float)info.logical_width / (float)info.logical_height;
            if (((uint32_t)(phase * 0.4f) & 1U) == 0U) {
                status = sulfur_transform_perspective_f32(1.05f, aspect,
                    0.1f, 50.0f, &projection);
            } else {
                status = sulfur_transform_orthographic_f32(-3.2f * aspect,
                    3.2f * aspect, -3.2f, 3.2f, 0.1f, 50.0f, &projection);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL &&
            info.logical_height != 0U) {
            sulfur_mat4f camera = sulfur_transform_compose_f32(
                sulfur_transform_rotate_y_f32(phase * 0.22f),
                sulfur_transform_translation_f32((sulfur_vec3f){0.0f, 0.0f, 8.0f}));
            sulfur_mat4f view;
            status = sulfur_transform_inverse_f32(camera, &view);
            const sulfur_vec3f offsets[3] = {
                {-1.0f, 0.0f, 0.0f}, {0.8f, 0.2f, -0.6f},
                {0.0f, -0.75f, 0.7f},
            };
            const float scales[3] = {1.3f, 1.1f, 0.85f};
            for (size_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
                sulfur_mat4f model = sulfur_transform_compose_f32(
                    sulfur_transform_translation_f32(offsets[i]),
                    sulfur_transform_compose_f32(
                        sulfur_transform_rotate_y_f32(phase * (0.7f + 0.3f * (float)i)),
                        sulfur_transform_compose_f32(
                            sulfur_transform_rotate_x_f32(phase * (0.4f + 0.2f * (float)i)),
                            sulfur_transform_scale_uniform_f32(scales[i]))));
                status = sulfur_graphics_draw_spatial(target, cube, white,
                    model, view, projection, depth);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_fill_rect(target, 20.0f, 20.0f, 170.0f,
                5.0f, (sulfur_graphics_color){0.95f, 0.75f, 0.30f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_window_frame_end(window);
            presented += status == SULFUR_STATUS_SUCCESS;
        }
        phase += 0.016f;
        (void)nanosleep(&delay, NULL);
    }
    sulfur_window_destroy(window);
    if (cube != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(cube);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Spatial example failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
