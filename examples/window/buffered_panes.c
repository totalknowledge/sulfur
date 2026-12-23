#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/showcase.h"

#include <stdlib.h>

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
    status = sulfur_graphics_set_orthographic(target, 0, 440, 0, 380);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_clear(target,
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

typedef struct buffered_demo {
    sulfur_pane *foreground, *overlay;
} buffered_demo;

static const sulfur_pane_configuration foreground_config = {
        .bounds = {180, 110, 440U, 380U},
        .stacking_order = 3,
        .visible = true,
        .buffered = true,
    };
static const sulfur_pane_configuration overlay_config = {
        .bounds = {110, 260, 650U, 120U},
        .stacking_order = 2,
        .visible = true,
    };

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    buffered_demo *demo = calloc(1, sizeof(*demo));
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *state = demo;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (frame->window != NULL && status == SULFUR_STATUS_SUCCESS) {
        status = showcase_create_pane(frame, &foreground_config, 900, 620, &demo->foreground);
    }
    if (frame->window != NULL && status == SULFUR_STATUS_SUCCESS) {
        status = showcase_create_pane(frame, &overlay_config, 900, 620, &demo->overlay);
    }
    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    (void)state;
    const uint32_t tick = frame->number;
    sulfur_graphics_target *target = frame->target;
    sulfur_status status = sulfur_graphics_clear(target, (sulfur_graphics_color){.05f, .08f, .14f, 1});
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_graphics_set_orthographic(target, 0, 900, 0, 620);
    for (uint32_t i = 0U; i < 24U && status == SULFUR_STATUS_SUCCESS; ++i) {
        float x = fmodf((float)(i * 61U) + (float)tick * (1.0f + i % 3U), 980.0f) - 60.0f;
        float y = 42.0f + (float)(i % 8U) * 75.0f;
        status = sulfur_graphics_fill_rounded_rect(target, x, y,
            96.0f, 48.0f, 18.0f,
            (sulfur_graphics_color){0.18f + 0.03f * (i % 7U),
                                    0.3f + 0.04f * (i % 5U),
                                    0.72f, 0.58f});
    }
    return status;
}

static sulfur_status draw_panes(void *state, const showcase_frame *frame)
{
    buffered_demo *demo = state;
    const uint32_t tick = frame->number;
    sulfur_graphics_target *target = NULL;
    sulfur_window_rect bounds = foreground_config.bounds;
    bounds.x += (int32_t)(105.0f * sinf((float)tick * 0.012f));
    bounds.y += (int32_t)(48.0f * cosf((float)tick * 0.016f));
    sulfur_status status = showcase_position_pane(frame, demo->foreground, bounds, 900, 620);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_stacking_order(demo->foreground,
            (tick / 180U) % 2U == 0U ? 3 : 1);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_reuse(demo->foreground);
        if (status == SULFUR_STATUS_RESOURCE_BUSY) {
            status = draw_foreground(demo->foreground);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = showcase_position_pane(frame, demo->overlay, overlay_config.bounds, 900, 620);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(demo->overlay, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_set_orthographic(target, 0, 650, 0, 120);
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
    if (target != NULL) {
        const sulfur_status end = sulfur_pane_frame_end(demo->overlay);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status == SULFUR_STATUS_SUCCESS && tick % 120U == 0U) {
        sulfur_pane_render_stats stats = {0};
        status = sulfur_pane_get_render_stats(demo->foreground, &stats);
        if (status == SULFUR_STATUS_SUCCESS) {
            printf("frame=%u foreground_renders=%llu image_reuses=%llu\n",
                tick, (unsigned long long)stats.render_count,
                (unsigned long long)stats.reuse_count);
        }
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    buffered_demo *demo = state;
    sulfur_pane_destroy(demo->foreground);
    sulfur_pane_destroy(demo->overlay);
    free(demo);
    return SULFUR_STATUS_SUCCESS;
}

const showcase_demo showcase_buffered_panes = {
    .open = open_demo, .draw = draw_demo, .close = close_demo, .draw_panes = draw_panes,
};
