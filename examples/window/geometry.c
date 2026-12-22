#include "examples/graphics/showcase.h"
#include <stdlib.h>

typedef struct draw_state {
    sulfur_graphics_geometry *triangle, *quadrilateral, *custom;
} draw_state;

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    draw_state *demo = calloc(1, sizeof(*demo));
    *state = demo;
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const float triangle_positions[][2] = {
        {-0.88f, 0.62f}, {-0.26f, 0.62f}, {-0.57f, -0.52f},
    };
    const float triangle_colors[][4] = {
        {0.95f, 0.32f, 0.30f, 1.0f},
        {0.99f, 0.76f, 0.32f, 1.0f},
        {0.26f, 0.79f, 0.79f, 1.0f},
    };
    const sulfur_graphics_geometry_description triangle_desc = {
        .positions = &triangle_positions[0][0],
        .position_components = 2U,
        .vertex_count = 3U,
        .colors = &triangle_colors[0][0],
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &triangle_desc, &demo->triangle);
    }
    const float quadrilateral_positions[][2] = {
        {-0.24f, -0.48f}, {0.25f, -0.48f},
        {0.25f, 0.48f}, {-0.24f, 0.48f},
    };
    const uint32_t quadrilateral_indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_description quadrilateral_desc = {
        .positions = &quadrilateral_positions[0][0],
        .position_components = 2U,
        .vertex_count = 4U,
        .indices = quadrilateral_indices,
        .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quadrilateral_desc,
                                                 &demo->quadrilateral);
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
    const sulfur_graphics_geometry_description custom_desc = {
        .positions = &custom_positions[0][0],
        .position_components = 3U,
        .vertex_count = 11U,
        .indices = custom_indices,
        .index_count = 30U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &custom_desc, &demo->custom);
    }
    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    const draw_state *demo = state;
    sulfur_graphics_target *target = frame->target;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const sulfur_graphics_color white = {1, 1, 1, 1};
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.08f, 0.10f, 0.15f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_set_orthographic(target,
            -1.0f, 1.0f, -1.0f, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_draw(target, demo->triangle, white);
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_draw(target, demo->quadrilateral,
            (sulfur_graphics_color){0.22f, 0.49f, 0.95f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_draw(target, demo->custom,
            (sulfur_graphics_color){0.92f, 0.42f, 0.66f, 0.85f});
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_draw(target, demo->quadrilateral,
            (sulfur_graphics_color){0.98f, 0.76f, 0.25f, 0.30f});
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    draw_state *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (demo->custom != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(demo->custom);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    if (demo->quadrilateral != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(demo->quadrilateral);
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

const showcase_demo showcase_geometry = {.open = open_demo, .draw = draw_demo, .close = close_demo};
