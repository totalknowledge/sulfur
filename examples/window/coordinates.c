#define _POSIX_C_SOURCE 200809L

#include "tests/integration/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <time.h>

static sulfur_status draw_pane(sulfur_pane *pane,
                               sulfur_graphics_geometry *geometry,
                               uint32_t mode, float phase)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_graphics_color backgrounds[] = {
        {0.12f, 0.20f, 0.31f, 1.0f},
        {0.18f, 0.15f, 0.29f, 1.0f},
        {0.11f, 0.29f, 0.25f, 1.0f},
        {0.30f, 0.19f, 0.18f, 1.0f},
    };
    const sulfur_graphics_color colors[] = {
        {0.30f, 0.78f, 1.0f, 1.0f},
        {0.86f, 0.56f, 1.0f, 1.0f},
        {0.42f, 0.94f, 0.69f, 1.0f},
        {1.0f, 0.72f, 0.43f, 1.0f},
    };
    status = sulfur_graphics_clear(target, backgrounds[mode]);
    if (status == SULFUR_STATUS_SUCCESS && mode == 1U) {
        status = sulfur_graphics_set_orthographic(target,
            -200.0f, 200.0f, 150.0f, -150.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS && mode == 2U) {
        float scroll = 35.0f * sinf(phase);
        status = sulfur_graphics_set_orthographic(target,
            -35.0f + scroll, 205.0f + scroll, -20.0f, 160.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS && mode == 3U) {
        status = sulfur_graphics_set_orthographic(target,
            -180.0f, 180.0f, 140.0f, -140.0f);
        sulfur_mat4f centered = sulfur_transform_translation_f32(
            (sulfur_vec3f){-80.0f, -65.0f, 0.0f});
        sulfur_mat4f scale = sulfur_transform_scale_f32(
            (sulfur_vec3f){1.2f + 0.2f * sinf(phase), 1.2f, 1.0f});
        sulfur_mat4f rotation = sulfur_transform_rotate_z_f32(phase);
        sulfur_mat4f transform = sulfur_transform_compose_f32(rotation,
            sulfur_transform_compose_f32(scale, centered));
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_apply_transform(target, transform);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(target, geometry, colors[mode]);
    }
    if (status == SULFUR_STATUS_SUCCESS && mode == 3U) {
        status = sulfur_graphics_set_orthographic(target,
            0.0f, 360.0f, 0.0f, 280.0f);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw(target, geometry,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 0.30f});
        }
    }
    sulfur_status end_status = sulfur_pane_frame_end(pane);
    return status == SULFUR_STATUS_SUCCESS ? end_status : status;
}

int main(int argc, char **argv)
{
    uint32_t frames;
    if (!sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: coordinates [--frames N]\n", stderr);
        return 2;
    }
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_geometry *geometry = NULL;
    sulfur_pane *base = NULL;
    sulfur_pane *panes[4] = {0};
    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur Coordinates";
    config.width = 1000U;
    config.height = 650U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_get_default_pane(window, &base);
    }
    const float positions[][2] = {
        {20.0f, 25.0f}, {95.0f, 25.0f},
        {95.0f, 105.0f}, {20.0f, 105.0f},
        {95.0f, 5.0f}, {155.0f, 65.0f}, {95.0f, 125.0f},
    };
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U, 4U, 5U, 6U};
    const sulfur_graphics_geometry_desc description = {
        .positions = &positions[0][0],
        .position_components = 2U,
        .vertex_count = 7U,
        .indices = indices,
        .index_count = 9U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &description, &geometry);
    }
    const sulfur_pane_config pane_configs[4] = {
        {.bounds = {50, 60, 420U, 260U}, .stacking_order = 1, .visible = true},
        {.bounds = {500, 65, 420U, 260U}, .stacking_order = 2, .visible = true},
        {.bounds = {80, 300, 420U, 260U}, .stacking_order = 3, .visible = true},
        {.bounds = {530, 310, 420U, 260U}, .stacking_order = 4, .visible = true},
    };
    for (size_t i = 0U; i < 4U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_pane_create(window, &pane_configs[i], &panes[i]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("GR-004 coordinates example: close the window to exit.");
    }
    const struct timespec delay = {.tv_nsec = 16000000L};
    uint32_t tick = 0U;
    uint32_t presented = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) &&
        (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
            status = sulfur_window_frame_begin(window, &target);
        }
        float phase = (float)tick * 0.012f;
        for (size_t i = 4U; i > 0U && status == SULFUR_STATUS_SUCCESS; --i) {
            status = draw_pane(panes[i - 1U], geometry, (uint32_t)i - 1U, phase);
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_pane_frame_begin(base, &target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_clear(target,
                    (sulfur_graphics_color){0.06f, 0.08f, 0.12f, 1.0f});
                sulfur_status end_status = sulfur_pane_frame_end(base);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = end_status;
                }
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_window_frame_end(window);
            presented += status == SULFUR_STATUS_SUCCESS;
        }
        ++tick;
        (void)nanosleep(&delay, NULL);
    }
    sulfur_window_destroy(window);
    if (geometry != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(geometry);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Coordinates example failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
