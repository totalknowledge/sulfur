#define _POSIX_C_SOURCE 200809L

#include "tests/integration/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <time.h>

static sulfur_status draw_pane(sulfur_pane *pane, sulfur_graphics_geometry *geometry,
                               sulfur_graphics_color background,
                               sulfur_graphics_color foreground)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_clear(target, background);
    if (status == SULFUR_STATUS_SUCCESS && geometry != NULL) {
        status = sulfur_graphics_set_orthographic(target,
            -1.0f, 1.0f, -1.0f, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS && geometry != NULL) {
        status = sulfur_graphics_draw(target, geometry, foreground);
    }
    sulfur_status end_status = sulfur_pane_frame_end(pane);
    return status == SULFUR_STATUS_SUCCESS ? end_status : status;
}

int main(int argc, char **argv)
{
    uint32_t frames;
    if (!sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: panes [--frames N]\n", stderr);
        return 2;
    }
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_geometry *triangle = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_pane *base = NULL;
    sulfur_pane *left = NULL;
    sulfur_pane *right = NULL;
    sulfur_pane *foreground = NULL;
    sulfur_pane *hidden = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur Panes";
    config.width = 900U;
    config.height = 600U;
    config.decorated = true;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_get_default_pane(window, &base);
    }
    const float triangle_positions[] = {
        -1.25f, 0.90f, 1.25f, 0.90f, 0.0f, -0.95f,
    };
    const sulfur_graphics_geometry_desc triangle_desc = {
        .positions = triangle_positions,
        .position_components = 2U,
        .vertex_count = 3U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &triangle_desc, &triangle);
    }
    const float quad_positions[] = {
        -1.15f, -1.10f, 1.15f, -1.10f,
        1.15f, 1.10f, -1.15f, 1.10f,
    };
    const uint32_t quad_indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_desc quad_desc = {
        .positions = quad_positions,
        .position_components = 2U,
        .vertex_count = 4U,
        .indices = quad_indices,
        .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }
    const sulfur_pane_config left_config = {
        .bounds = {.x = 80, .y = 100, .width = 430U, .height = 360U},
        .stacking_order = 1,
        .visible = true,
    };
    const sulfur_pane_config right_config = {
        .bounds = {.x = 360, .y = 140, .width = 390U, .height = 340U},
        .stacking_order = 2,
        .visible = true,
    };
    const sulfur_pane_config foreground_config = {
        .bounds = {.x = 360, .y = 140, .width = 390U, .height = 340U},
        .stacking_order = 3,
        .visible = true,
    };
    const sulfur_pane_config hidden_config = {
        .bounds = {.x = 200, .y = 220, .width = 300U, .height = 240U},
        .stacking_order = 4,
        .visible = false,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &left_config, &left);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &right_config, &right);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &foreground_config, &foreground);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &hidden_config, &hidden);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("GR-003 panes example: close the window to exit.");
    }
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const struct timespec delay = {.tv_nsec = 16000000L};
    uint32_t tick = 0U;
    uint32_t presented = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) &&
        (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
            break;
        }
        sulfur_window_rect left_bounds = left_config.bounds;
        left_bounds.x += (int32_t)(48.0f * sinf((float)tick * 0.018f));
        left_bounds.y += (int32_t)(30.0f * cosf((float)tick * 0.014f));
        sulfur_window_rect right_bounds = right_config.bounds;
        right_bounds.x += (int32_t)(72.0f * cosf((float)tick * 0.012f));
        right_bounds.y += (int32_t)(35.0f * sinf((float)tick * 0.016f));
        sulfur_window_rect foreground_bounds = right_bounds;
        if ((tick / 120U) % 2U != 0U) {
            foreground_bounds.x -= 110;
            foreground_bounds.y += 80;
        }
        status = sulfur_pane_set_bounds(left, &left_bounds);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_set_bounds(right, &right_bounds);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_set_bounds(foreground, &foreground_bounds);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_set_stacking_order(foreground,
                (tick / 150U) % 2U == 0U ? 3 : 1);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_set_visible(hidden, (tick / 180U) % 2U != 0U);
        }
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_pane(foreground, triangle,
                (sulfur_graphics_color){0.95f, 0.74f, 0.36f, 0.22f},
                (sulfur_graphics_color){0.96f, 0.97f, 1.0f, 0.78f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_pane(right, quad,
                (sulfur_graphics_color){0.29f, 0.20f, 0.48f, 1.0f},
                (sulfur_graphics_color){0.87f, 0.48f, 0.72f, 0.88f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_pane(left, triangle,
                (sulfur_graphics_color){0.10f, 0.40f, 0.54f, 1.0f},
                (sulfur_graphics_color){0.26f, 0.89f, 0.80f, 0.85f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_pane(hidden, quad,
                (sulfur_graphics_color){0.70f, 0.13f, 0.28f, 1.0f}, white);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_pane(base, NULL,
                (sulfur_graphics_color){0.07f, 0.09f, 0.14f, 1.0f}, white);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
            presented += status == SULFUR_STATUS_SUCCESS;
        }
        ++tick;
        (void)nanosleep(&delay, NULL);
    }
    sulfur_window_destroy(window);
    if (quad != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(quad);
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
        fprintf(stderr, "Panes example failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
