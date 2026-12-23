#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/showcase.h"

#include <stdlib.h>

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static sulfur_status render_content(sulfur_graphics_target *target,
                               sulfur_graphics_geometry *triangle,
                               uint32_t kind, uint32_t tick)
{
    const sulfur_graphics_color transparent = {0.0f, 0.0f, 0.0f, 0.0f};
    sulfur_status status = sulfur_graphics_clear(target, kind == 0U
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
    return status;
}

typedef struct hybrid_demo {
    sulfur_graphics_geometry *triangle;
    sulfur_pane *panes[3];
} hybrid_demo;

static const sulfur_pane_configuration pane_configs[3] = {
        {.bounds = {80, 145, 350U, 310U}, .stacking_order = 1, .visible = true},
        {.bounds = {475, 220, 320U, 260U}, .stacking_order = 2, .visible = true},
        {.bounds = {280, 50, 360U, 105U}, .stacking_order = 3, .visible = true},
    };

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    hybrid_demo *demo = calloc(1, sizeof(*demo));
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *state = demo;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const float positions[] = {120.0f, 55.0f, 170.0f, 55.0f,
                               145.0f, 105.0f};
    const sulfur_graphics_geometry_description triangle_desc = {
        .positions = positions, .position_components = 2U,
        .vertex_count = 3U, .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &triangle_desc, &demo->triangle);
    }
    for (unsigned i = 0; frame->window != NULL && i < 3 && status == SULFUR_STATUS_SUCCESS; ++i)
        status = showcase_create_pane(frame, &pane_configs[i], 960, 640, &demo->panes[i]);
    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    hybrid_demo *demo = state;
    sulfur_status status = sulfur_graphics_set_orthographic(frame->target, 0, 960, 0, 640);
    if (status == SULFUR_STATUS_SUCCESS)
        status = render_content(frame->target, demo->triangle, 0, frame->number);
    return status;
}

static sulfur_status draw_panes(void *state, const showcase_frame *frame)
{
    hybrid_demo *demo = state;
    const uint32_t tick = frame->number;
    sulfur_window_rect first_bounds = pane_configs[0].bounds;
    first_bounds.x += (int32_t)(42.0f * sinf((float)tick * 0.013f));
    sulfur_window_rect second_bounds = pane_configs[1].bounds;
    second_bounds.y += (int32_t)(38.0f * cosf((float)tick * 0.017f));
    sulfur_status status = showcase_position_pane(frame, demo->panes[0], first_bounds, 960, 640);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = showcase_position_pane(frame, demo->panes[1], second_bounds, 960, 640);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_stacking_order(demo->panes[1],
            (tick / 180U) % 2U == 0U ? 2 : 4);
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = showcase_position_pane(frame, demo->panes[2], pane_configs[2].bounds, 960, 640);
    for (unsigned i = 0; i < 3 && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (i < 2) {
            status = sulfur_pane_frame_reuse(demo->panes[i]);
            if (status == SULFUR_STATUS_SUCCESS) continue;
            if (status != SULFUR_STATUS_RESOURCE_BUSY) break;
        }
        sulfur_graphics_target *target = NULL;
        status = sulfur_pane_frame_begin(demo->panes[i], &target);
        if (status != SULFUR_STATUS_SUCCESS) break;
        status = sulfur_graphics_set_orthographic(target, 0, (float)pane_configs[i].bounds.width,
            0, (float)pane_configs[i].bounds.height);
        if (status == SULFUR_STATUS_SUCCESS) status = render_content(target, demo->triangle, i + 1, tick);
        const sulfur_status end = sulfur_pane_frame_end(demo->panes[i]);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status == SULFUR_STATUS_SUCCESS && tick % 120U == 0U) {
        sulfur_window_render_stats stats = {0};
        status = sulfur_window_get_render_stats(frame->window, &stats);
        if (status == SULFUR_STATUS_SUCCESS) {
            printf("frame=%u direct=%u buffered=%u cache_hits=%llu "
                   "pane_redraws=%llu retained_gpu_memory_bytes=%llu\n", tick,
                   stats.direct_panes, stats.buffered_panes,
                   (unsigned long long)stats.cache_hits,
                   (unsigned long long)stats.pane_redraws,
                   (unsigned long long)stats.retained_gpu_bytes);
        }
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    hybrid_demo *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0; i < 3; ++i) sulfur_pane_destroy(demo->panes[i]);
    if (demo->triangle != NULL) status = sulfur_graphics_geometry_destroy(demo->triangle);
    free(demo);
    return status;
}

const showcase_demo showcase_hybrid = {
    .open = open_demo, .draw = draw_demo, .close = close_demo, .draw_panes = draw_panes,
};
