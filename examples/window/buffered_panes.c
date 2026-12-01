#define _POSIX_C_SOURCE 200809L

#include "tests/integration/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <time.h>

static sulfur_status draw_foreground(sulfur_pane *pane)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_clear(target,
        (sulfur_graphics_color){0.0f, 0.0f, 0.0f, 0.0f});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rounded_rect(target, 18.0f, 18.0f,
            404.0f, 344.0f, 28.0f,
            (sulfur_graphics_color){0.12f, 0.16f, 0.24f, 0.86f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_stroke_rect(target, 32.0f, 32.0f,
            376.0f, 316.0f, 3.0f,
            (sulfur_graphics_color){0.86f, 0.91f, 1.0f, 0.72f});
    }
    for (uint32_t row = 0U; row < 7U && status == SULFUR_STATUS_SUCCESS; ++row) {
        for (uint32_t column = 0U; column < 9U && status == SULFUR_STATUS_SUCCESS;
             ++column) {
            float x = 58.0f + (float)column * 40.0f;
            float y = 64.0f + (float)row * 40.0f;
            float hue = (float)(row + column) / 15.0f;
            status = sulfur_graphics_fill_rounded_rect(target,
                x, y, 24.0f, 24.0f, 12.0f,
                (sulfur_graphics_color){0.25f + 0.7f * hue,
                                        0.86f - 0.45f * hue,
                                        0.96f, 0.9f});
            if (status == SULFUR_STATUS_SUCCESS && column < 8U) {
                status = sulfur_graphics_stroke_line(target,
                    x + 24.0f, y + 12.0f, x + 40.0f, y + 12.0f,
                    2.0f, (sulfur_graphics_color){0.85f, 0.91f, 1.0f, 0.6f});
            }
        }
    }
    sulfur_status end = sulfur_pane_frame_end(pane);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

int main(int argc, char **argv)
{
    uint32_t frames;
    if (!sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: buffered_panes [--frames N]\n", stderr);
        return 2;
    }
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_pane *base = NULL;
    sulfur_pane *foreground = NULL;
    sulfur_pane *overlay = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur Buffered Panes";
    config.width = 900U;
    config.height = 620U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_get_default_pane(window, &base);
    }
    const sulfur_pane_config foreground_config = {
        .bounds = {180, 110, 440U, 380U},
        .stacking_order = 3,
        .visible = true,
        .buffered = true,
    };
    const sulfur_pane_config overlay_config = {
        .bounds = {110, 260, 650U, 120U},
        .stacking_order = 2,
        .visible = true,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &foreground_config, &foreground);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &overlay_config, &overlay);
    }
    const struct timespec delay = {.tv_nsec = 16000000L};
    uint32_t tick = 0U;
    uint32_t presented = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) &&
        (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
            break;
        }
        sulfur_window_rect bounds = foreground_config.bounds;
        bounds.x += (int32_t)(105.0f * sinf((float)tick * 0.012f));
        bounds.y += (int32_t)(48.0f * cosf((float)tick * 0.016f));
        status = sulfur_pane_set_bounds(foreground, &bounds);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_set_stacking_order(foreground,
                (tick / 180U) % 2U == 0U ? 3 : 1);
        }
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_reuse(foreground);
            if (status == SULFUR_STATUS_RESOURCE_BUSY) {
                status = draw_foreground(foreground);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(base, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.05f, 0.08f, 0.14f, 1.0f});
        }
        for (uint32_t i = 0U; i < 24U && status == SULFUR_STATUS_SUCCESS; ++i) {
            float x = fmodf((float)(i * 61U) + (float)tick * (1.0f + i % 3U), 980.0f) - 60.0f;
            float y = 42.0f + (float)(i % 8U) * 75.0f;
            status = sulfur_graphics_fill_rounded_rect(target, x, y,
                96.0f, 48.0f, 18.0f,
                (sulfur_graphics_color){0.18f + 0.03f * (i % 7U),
                                        0.3f + 0.04f * (i % 5U),
                                        0.72f, 0.58f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(base);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(overlay, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.0f, 0.0f, 0.0f, 0.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_fill_rounded_rect(target,
                20.0f + 180.0f * sinf((float)tick * 0.01f),
                42.0f, 260.0f, 34.0f, 17.0f,
                (sulfur_graphics_color){1.0f, 0.6f, 0.25f, 0.72f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(overlay);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
            presented += status == SULFUR_STATUS_SUCCESS;
        }
        if (status == SULFUR_STATUS_SUCCESS && tick % 120U == 0U) {
            sulfur_pane_render_stats stats = {0};
            status = sulfur_pane_get_render_stats(foreground, &stats);
            if (status == SULFUR_STATUS_SUCCESS) {
                printf("frame=%u foreground_renders=%llu image_reuses=%llu\n",
                    tick, (unsigned long long)stats.render_count,
                    (unsigned long long)stats.reuse_count);
            }
        }
        ++tick;
        (void)nanosleep(&delay, NULL);
    }
    sulfur_window_destroy(window);
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Buffered panes example failed: %s\n",
                sulfur_status_string(status));
        return 1;
    }
    return 0;
}
