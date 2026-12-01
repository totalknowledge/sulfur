#define _POSIX_C_SOURCE 200809L

#include "tests/integration/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static sulfur_status draw_pane(sulfur_pane *pane,
                               sulfur_graphics_geometry *triangle,
                               uint32_t kind, uint32_t tick)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_graphics_color transparent = {0.0f, 0.0f, 0.0f, 0.0f};
    status = sulfur_graphics_clear(target, kind == 0U
        ? (sulfur_graphics_color){0.06f, 0.09f, 0.15f, 1.0f} : transparent);
    if (kind == 0U) {
        for (uint32_t i = 0U; i < 18U && status == SULFUR_STATUS_SUCCESS; ++i) {
            float x = fmodf((float)(i * 83U) + (float)tick * (1.0f + i % 3U),
                            1080.0f) - 80.0f;
            float y = 38.0f + (float)(i % 7U) * 88.0f;
            status = sulfur_graphics_fill_rounded_rect(target, x, y,
                120.0f, 52.0f, 20.0f,
                (sulfur_graphics_color){0.18f + 0.025f * (i % 7U),
                                        0.34f + 0.035f * (i % 5U),
                                        0.78f, 0.62f});
        }
    } else if (kind == 1U) {
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_fill_rounded_rect(target, 12.0f, 12.0f,
                326.0f, 286.0f, 26.0f,
                (sulfur_graphics_color){0.13f, 0.17f, 0.24f, 0.88f});
        }
        for (uint32_t row = 0U; row < 8U && status == SULFUR_STATUS_SUCCESS; ++row) {
            for (uint32_t column = 0U; column < 9U && status == SULFUR_STATUS_SUCCESS;
                 ++column) {
                status = sulfur_graphics_fill_rounded_rect(target,
                    32.0f + (float)column * 35.0f,
                    34.0f + (float)row * 31.0f,
                    20.0f, 20.0f, 10.0f,
                    (sulfur_graphics_color){0.3f + 0.07f * (column % 6U),
                                            0.78f - 0.04f * (row % 6U),
                                            0.96f, 0.88f});
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw(target, triangle,
                (sulfur_graphics_color){1.0f, 0.58f, 0.32f, 0.7f});
        }
    } else if (kind == 2U) {
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_fill_rounded_rect(target, 10.0f, 10.0f,
                300.0f, 240.0f, 24.0f,
                (sulfur_graphics_color){0.21f, 0.13f, 0.25f, 0.85f});
        }
        for (uint32_t i = 0U; i < 30U && status == SULFUR_STATUS_SUCCESS; ++i) {
            float y = 28.0f + (float)i * 7.0f;
            status = sulfur_graphics_stroke_line(target, 25.0f, y,
                290.0f, y + 14.0f, 2.5f,
                (sulfur_graphics_color){0.9f, 0.4f + 0.01f * i,
                                        0.8f, 0.58f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw(target, triangle,
                (sulfur_graphics_color){0.4f, 1.0f, 0.68f, 0.8f});
        }
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rounded_rect(target,
            26.0f + 110.0f * sinf((float)tick * 0.022f),
            24.0f, 220.0f, 52.0f, 24.0f,
            (sulfur_graphics_color){1.0f, 0.73f, 0.28f, 0.78f});
    }
    sulfur_status end = sulfur_pane_frame_end(pane);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static double elapsed_ms(struct timespec start, struct timespec end)
{
    return (double)(end.tv_sec - start.tv_sec) * 1000.0 +
           (double)(end.tv_nsec - start.tv_nsec) / 1000000.0;
}

int main(int argc, char **argv)
{
    float retention = .5f;
    uint32_t frames = 0U;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc &&
            sulfur_example_parse_frames(argv[i + 1], &frames)) {
            ++i;
        } else if (strcmp(argv[i], "--retention") == 0 && i + 1 < argc) {
            char *end;
            const char *text = argv[++i];
            retention = strtof(text, &end);
            if (end == text || *end != '\0' || !isfinite(retention) || retention < 0.f || retention > 1.f) {
                fputs("Retention must be between 0 and 1.\n", stderr);
                return 2;
            }
        } else {
            fputs("Usage: hybrid [--retention 0.0..1.0] [--frames N]\n", stderr);
            return 2;
        }
    }
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_geometry *triangle = NULL;
    sulfur_pane *base = NULL;
    sulfur_pane *panes[3] = {0};
    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur Hybrid Rendering";
    config.width = 960U;
    config.height = 640U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_retention_preference(graphics, retention);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_get_default_pane(window, &base);
    }
    const float positions[] = {120.0f, 55.0f, 170.0f, 55.0f,
                               145.0f, 105.0f};
    const sulfur_graphics_geometry_desc triangle_desc = {
        .positions = positions, .position_components = 2U,
        .vertex_count = 3U, .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &triangle_desc, &triangle);
    }
    const sulfur_pane_config pane_configs[3] = {
        {.bounds = {80, 145, 350U, 310U}, .stacking_order = 1, .visible = true},
        {.bounds = {475, 220, 320U, 260U}, .stacking_order = 2, .visible = true},
        {.bounds = {280, 50, 360U, 105U}, .stacking_order = 3, .visible = true},
    };
    for (size_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_pane_create(window, &pane_configs[i], &panes[i]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("Hybrid retention preference: %.2f; close the window to exit.\n",
               retention);
    }
    const struct timespec delay = {.tv_nsec = 16000000L};
    uint32_t tick = 0U;
    uint32_t presented = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) && (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
            break;
        }
        sulfur_window_rect first_bounds = pane_configs[0].bounds;
        first_bounds.x += (int32_t)(42.0f * sinf((float)tick * 0.013f));
        sulfur_window_rect second_bounds = pane_configs[1].bounds;
        second_bounds.y += (int32_t)(38.0f * cosf((float)tick * 0.017f));
        status = sulfur_pane_set_bounds(panes[0], &first_bounds);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_set_bounds(panes[1], &second_bounds);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_set_stacking_order(panes[1],
                (tick / 180U) % 2U == 0U ? 2 : 4);
        }
        struct timespec start = {0};
        struct timespec end = {0};
        if (status == SULFUR_STATUS_SUCCESS) {
            (void)clock_gettime(CLOCK_MONOTONIC, &start);
        }
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_pane(base, triangle, 0U, tick);
        }
        for (size_t i = 0U; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
            status = sulfur_pane_frame_reuse(panes[i]);
            if (status == SULFUR_STATUS_RESOURCE_BUSY) {
                status = draw_pane(panes[i], triangle, (uint32_t)i + 1U, tick);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_pane(panes[2], triangle, 3U, tick);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
            presented += status == SULFUR_STATUS_SUCCESS;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            (void)clock_gettime(CLOCK_MONOTONIC, &end);
        }
        if (status == SULFUR_STATUS_SUCCESS && tick % 120U == 0U) {
            sulfur_window_render_stats stats = {0};
            status = sulfur_window_get_render_stats(window, &stats);
            if (status == SULFUR_STATUS_SUCCESS) {
                printf("frame=%u direct=%u buffered=%u cache_hits=%llu "
                       "pane_redraws=%llu retained_gpu_memory_bytes=%llu "
                       "frame_execution_ms=%.3f\n", tick,
                       stats.direct_panes, stats.buffered_panes,
                       (unsigned long long)stats.cache_hits,
                       (unsigned long long)stats.pane_redraws,
                       (unsigned long long)stats.retained_gpu_bytes,
                       elapsed_ms(start, end));
            }
        }
        ++tick;
        (void)nanosleep(&delay, NULL);
    }
    sulfur_window_destroy(window);
    if (triangle != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(triangle);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Hybrid example failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
