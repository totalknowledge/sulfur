#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/showcase.h"

#include <stdlib.h>

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <time.h>

static sulfur_status draw_mapping(sulfur_graphics_target *target,
                               sulfur_graphics_geometry *geometry,
                               uint32_t mode, float phase)
{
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
    sulfur_status status = sulfur_graphics_clear(target, backgrounds[mode]);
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
    return status;
}

typedef struct mapping_demo {
    sulfur_graphics_geometry *geometry;
    sulfur_pane *panes[4];
} mapping_demo;

static const sulfur_pane_configuration pane_configs[4] = {
        {.bounds = {50, 60, 420U, 260U}, .stacking_order = 1, .visible = true},
        {.bounds = {500, 65, 420U, 260U}, .stacking_order = 2, .visible = true},
        {.bounds = {80, 300, 420U, 260U}, .stacking_order = 3, .visible = true},
        {.bounds = {530, 310, 420U, 260U}, .stacking_order = 4, .visible = true},
    };

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    mapping_demo *demo = calloc(1, sizeof(*demo));
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *state = demo;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const float positions[][2] = {
        {20.0f, 25.0f}, {95.0f, 25.0f},
        {95.0f, 105.0f}, {20.0f, 105.0f},
        {95.0f, 5.0f}, {155.0f, 65.0f}, {95.0f, 125.0f},
    };
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U, 4U, 5U, 6U};
    const sulfur_graphics_geometry_description description = {
        .positions = &positions[0][0],
        .position_components = 2U,
        .vertex_count = 7U,
        .indices = indices,
        .index_count = 9U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &description, &demo->geometry);
    }
    for (unsigned i = 0; frame->window != NULL && i < 4 && status == SULFUR_STATUS_SUCCESS; ++i)
        status = showcase_create_pane(frame, &pane_configs[i], 1000, 650, &demo->panes[i]);
    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    mapping_demo *demo = state;
    if (frame->window == NULL)
        return draw_mapping(frame->target, demo->geometry, frame->number % 4, (float)frame->number * .012f);
    return sulfur_graphics_clear(frame->target, (sulfur_graphics_color){.06f, .08f, .12f, 1});
}

static sulfur_status draw_panes(void *state, const showcase_frame *frame)
{
    mapping_demo *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0; i < 4 && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = showcase_position_pane(frame, demo->panes[i], pane_configs[i].bounds, 1000, 650);
        if (status != SULFUR_STATUS_SUCCESS) break;
        sulfur_graphics_target *target = NULL;
        status = sulfur_pane_frame_begin(demo->panes[i], &target);
        if (status != SULFUR_STATUS_SUCCESS) break;
        status = draw_mapping(target, demo->geometry, i, (float)frame->number * .012f);
        const sulfur_status end = sulfur_pane_frame_end(demo->panes[i]);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    mapping_demo *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0; i < 4; ++i) sulfur_pane_destroy(demo->panes[i]);
    if (demo->geometry != NULL) status = sulfur_graphics_geometry_destroy(demo->geometry);
    free(demo);
    return status;
}

const showcase_demo showcase_pane_coordinates = {
    .open = open_demo, .draw = draw_demo, .close = close_demo, .draw_panes = draw_panes,
};
