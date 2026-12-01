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
        fputs("Usage: geometry [--frames N]\n", stderr);
        return 2;
    }
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_geometry *triangle = NULL;
    sulfur_graphics_geometry *quadrilateral = NULL;
    sulfur_graphics_geometry *custom = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur Geometry";
    config.width = 960U;
    config.height = 600U;
    config.decorated = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &graphics);
    }
    const float triangle_positions[][2] = {
        {-0.88f, 0.62f}, {-0.26f, 0.62f}, {-0.57f, -0.52f},
    };
    const float triangle_colors[][4] = {
        {0.95f, 0.32f, 0.30f, 1.0f},
        {0.99f, 0.76f, 0.32f, 1.0f},
        {0.26f, 0.79f, 0.79f, 1.0f},
    };
    const sulfur_graphics_geometry_desc triangle_desc = {
        .positions = &triangle_positions[0][0],
        .position_components = 2U,
        .vertex_count = 3U,
        .colors = &triangle_colors[0][0],
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &triangle_desc, &triangle);
    }
    const float quadrilateral_positions[][2] = {
        {-0.24f, -0.48f}, {0.25f, -0.48f},
        {0.25f, 0.48f}, {-0.24f, 0.48f},
    };
    const uint32_t quadrilateral_indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_desc quadrilateral_desc = {
        .positions = &quadrilateral_positions[0][0],
        .position_components = 2U,
        .vertex_count = 4U,
        .indices = quadrilateral_indices,
        .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quadrilateral_desc,
                                                 &quadrilateral);
    }
    const float custom_positions[][3] = {
        {0.61f, 0.02f, 0.0f},
        {0.61f, -0.58f, 0.0f}, {0.72f, -0.20f, 0.0f},
        {0.94f, -0.18f, 0.0f}, {0.77f, 0.08f, 0.0f},
        {0.83f, 0.52f, 0.0f}, {0.61f, 0.30f, 0.0f},
        {0.39f, 0.52f, 0.0f}, {0.45f, 0.08f, 0.0f},
        {0.28f, -0.18f, 0.0f}, {0.50f, -0.20f, 0.0f},
    };
    const uint32_t custom_indices[] = {
        0U, 1U, 2U, 0U, 2U, 3U, 0U, 3U, 4U, 0U, 4U, 5U,
        0U, 5U, 6U, 0U, 6U, 7U, 0U, 7U, 8U, 0U, 8U, 9U,
        0U, 9U, 10U, 0U, 10U, 1U,
    };
    const sulfur_graphics_geometry_desc custom_desc = {
        .positions = &custom_positions[0][0],
        .position_components = 3U,
        .vertex_count = 11U,
        .indices = custom_indices,
        .index_count = 30U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &custom_desc, &custom);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("GR-002 geometry example: close the window to exit.");
    }
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const struct timespec delay = {.tv_nsec = 16000000L};
    uint32_t presented = 0U;
    sulfur_window_info previous = {0};
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) &&
        (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        sulfur_window_info info;
        if (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
            status = sulfur_window_get_info(window, &info);
        }
        if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
            break;
        }
        if (info.minimized || (frames == 0U && presented != 0U &&
            info.logical_width == previous.logical_width && info.logical_height == previous.logical_height &&
            info.display_scale == previous.display_scale)) {
            status = sulfur_window_wait_events(context);
            continue;
        }
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.08f, 0.10f, 0.15f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_set_orthographic(target,
                -1.0f, 1.0f, -1.0f, 1.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_draw(target, triangle, white);
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_draw(target, quadrilateral,
                (sulfur_graphics_color){0.22f, 0.49f, 0.95f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_draw(target, custom,
                (sulfur_graphics_color){0.92f, 0.42f, 0.66f, 0.85f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_draw(target, quadrilateral,
                (sulfur_graphics_color){0.98f, 0.76f, 0.25f, 0.30f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_window_frame_end(window);
            if (status == SULFUR_STATUS_SUCCESS) {
                previous = info;
                ++presented;
            }
        }
        (void)nanosleep(&delay, NULL);
    }
    sulfur_window_destroy(window);
    if (custom != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(custom);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    if (quadrilateral != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(quadrilateral);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    if (triangle != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(triangle);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Geometry example failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
