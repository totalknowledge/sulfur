#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/showcase.h"

#include <stdlib.h>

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

typedef struct stacking_demo {
    sulfur_graphics_geometry *triangle, *quad;
    sulfur_pane *left, *right, *foreground, *hidden;
} stacking_demo;

static const sulfur_pane_configuration left_config = {
        .bounds = {.x = 80, .y = 100, .width = 430U, .height = 360U},
        .stacking_order = 1,
        .visible = true,
    };
static const sulfur_pane_configuration right_config = {
        .bounds = {.x = 360, .y = 140, .width = 390U, .height = 340U},
        .stacking_order = 2,
        .visible = true,
    };
static const sulfur_pane_configuration foreground_config = {
        .bounds = {.x = 360, .y = 140, .width = 390U, .height = 340U},
        .stacking_order = 3,
        .visible = true,
    };
static const sulfur_pane_configuration hidden_config = {
        .bounds = {.x = 200, .y = 220, .width = 300U, .height = 240U},
        .stacking_order = 4,
        .visible = false,
    };

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    stacking_demo *demo = calloc(1, sizeof(*demo));
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *state = demo;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const float triangle_positions[] = {
        -1.25f, 0.90f, 1.25f, 0.90f, 0.0f, -0.95f,
    };
    const sulfur_graphics_geometry_description triangle_desc = {
        .positions = triangle_positions,
        .position_components = 2U,
        .vertex_count = 3U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &triangle_desc, &demo->triangle);
    }
    const float quad_positions[] = {
        -1.15f, -1.10f, 1.15f, -1.10f,
        1.15f, 1.10f, -1.15f, 1.10f,
    };
    const uint32_t quad_indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_description quad_desc = {
        .positions = quad_positions,
        .position_components = 2U,
        .vertex_count = 4U,
        .indices = quad_indices,
        .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &demo->quad);
    }
    if (frame->window != NULL && status == SULFUR_STATUS_SUCCESS) {
        status = showcase_create_pane(frame, &left_config, 900, 600, &demo->left);
    }
    if (frame->window != NULL && status == SULFUR_STATUS_SUCCESS) {
        status = showcase_create_pane(frame, &right_config, 900, 600, &demo->right);
    }
    if (frame->window != NULL && status == SULFUR_STATUS_SUCCESS) {
        status = showcase_create_pane(frame, &foreground_config, 900, 600, &demo->foreground);
    }
    if (frame->window != NULL && status == SULFUR_STATUS_SUCCESS) {
        status = showcase_create_pane(frame, &hidden_config, 900, 600, &demo->hidden);
    }
    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    stacking_demo *demo = state;
    sulfur_status status = sulfur_graphics_clear(frame->target, (sulfur_graphics_color){.07f, .09f, .14f, 1});
    if (frame->window == NULL && status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(frame->target, -1, 1, -1, 1);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_graphics_draw(frame->target, demo->triangle, (sulfur_graphics_color){.26f, .89f, .80f, 1});
    }
    return status;
}

static sulfur_status draw_panes(void *state, const showcase_frame *frame)
{
    stacking_demo *demo = state;
    const uint32_t tick = frame->number;
    const sulfur_graphics_color white = {1, 1, 1, 1};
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
    sulfur_status status = showcase_position_pane(frame, demo->left, left_bounds, 900, 600);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = showcase_position_pane(frame, demo->right, right_bounds, 900, 600);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = showcase_position_pane(frame, demo->foreground, foreground_bounds, 900, 600);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_stacking_order(demo->foreground,
            (tick / 150U) % 2U == 0U ? 3 : 1);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_visible(demo->hidden, (tick / 180U) % 2U != 0U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_pane(demo->foreground, demo->triangle,
            (sulfur_graphics_color){0.95f, 0.74f, 0.36f, 0.22f},
            (sulfur_graphics_color){0.96f, 0.97f, 1.0f, 0.78f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_pane(demo->right, demo->quad,
            (sulfur_graphics_color){0.29f, 0.20f, 0.48f, 1.0f},
            (sulfur_graphics_color){0.87f, 0.48f, 0.72f, 0.88f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_pane(demo->left, demo->triangle,
            (sulfur_graphics_color){0.10f, 0.40f, 0.54f, 1.0f},
            (sulfur_graphics_color){0.26f, 0.89f, 0.80f, 0.85f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_pane(demo->hidden, demo->quad,
            (sulfur_graphics_color){0.70f, 0.13f, 0.28f, 1.0f}, white);
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    stacking_demo *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_pane_destroy(demo->hidden);
    sulfur_pane_destroy(demo->foreground);
    sulfur_pane_destroy(demo->right);
    sulfur_pane_destroy(demo->left);
    if (demo->quad != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(demo->quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    if (demo->triangle != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(demo->triangle);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    free(demo);
    return status;
}

const showcase_demo showcase_panes = {
    .open = open_demo, .draw = draw_demo, .close = close_demo, .draw_panes = draw_panes,
};
