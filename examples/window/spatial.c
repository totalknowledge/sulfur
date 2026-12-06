#include "examples/graphics/showcase.h"
#include <stdlib.h>

typedef struct draw_state {
    sulfur_graphics_geometry *cube;
} draw_state;

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    draw_state *demo = calloc(1, sizeof(*demo));
    *state = demo;
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const float positions[8][3] = {
        {-1.0f, -1.0f, -1.0f}, {1.0f, -1.0f, -1.0f},
        {1.0f, 1.0f, -1.0f}, {-1.0f, 1.0f, -1.0f},
        {-1.0f, -1.0f, 1.0f}, {1.0f, -1.0f, 1.0f},
        {1.0f, 1.0f, 1.0f}, {-1.0f, 1.0f, 1.0f},
    };
    const float colors[8][4] = {
        {0.96f, 0.32f, 0.30f, 1.0f}, {0.95f, 0.72f, 0.28f, 1.0f},
        {0.32f, 0.86f, 0.43f, 1.0f}, {0.29f, 0.77f, 0.93f, 1.0f},
        {0.74f, 0.42f, 0.95f, 1.0f}, {0.98f, 0.52f, 0.65f, 1.0f},
        {0.48f, 0.88f, 0.84f, 1.0f}, {0.88f, 0.85f, 0.38f, 1.0f},
    };
    const uint32_t indices[36] = {
        0U, 2U, 1U, 0U, 3U, 2U,
        4U, 5U, 6U, 4U, 6U, 7U,
        0U, 1U, 5U, 0U, 5U, 4U,
        3U, 7U, 6U, 3U, 6U, 2U,
        1U, 2U, 6U, 1U, 6U, 5U,
        0U, 4U, 7U, 0U, 7U, 3U,
    };
    const sulfur_graphics_geometry_desc desc = {
        .positions = &positions[0][0],
        .position_components = 3U,
        .vertex_count = 8U,
        .colors = &colors[0][0],
        .indices = indices,
        .index_count = 36U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &desc, &demo->cube);
    }
    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    const draw_state *demo = state;
    sulfur_graphics_target *target = frame->target;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const sulfur_graphics_depth_state depth = {
        .test = true, .write = true,
        .cull = SULFUR_GRAPHICS_CULL_BACK,
        .clockwise_front = true,
    };
    const float phase = (float)frame->elapsed;
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.07f, 0.09f, 0.14f, 1.0f});
    }
    sulfur_mat4f projection;
    if (status == SULFUR_STATUS_SUCCESS && target != NULL &&
        frame->height != 0U) {
        float aspect = (float)frame->width / (float)frame->height;
        if (((uint32_t)(phase * 0.4f) & 1U) == 0U) {
            status = sulfur_transform_perspective_f32(1.05f, aspect,
                0.1f, 50.0f, &projection);
        } else {
            status = sulfur_transform_orthographic_f32(-3.2f * aspect,
                3.2f * aspect, -3.2f, 3.2f, 0.1f, 50.0f, &projection);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL &&
        frame->height != 0U) {
        sulfur_mat4f camera = sulfur_transform_compose_f32(
            sulfur_transform_rotate_y_f32(phase * 0.22f),
            sulfur_transform_translation_f32((sulfur_vec3f){0.0f, 0.0f, 8.0f}));
        sulfur_mat4f view;
        status = sulfur_transform_inverse_f32(camera, &view);
        const sulfur_vec3f offsets[3] = {
            {-1.0f, 0.0f, 0.0f}, {0.8f, 0.2f, -0.6f},
            {0.0f, -0.75f, 0.7f},
        };
        const float scales[3] = {1.3f, 1.1f, 0.85f};
        for (size_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
            sulfur_mat4f model = sulfur_transform_compose_f32(
                sulfur_transform_translation_f32(offsets[i]),
                sulfur_transform_compose_f32(
                    sulfur_transform_rotate_y_f32(phase * (0.7f + 0.3f * (float)i)),
                    sulfur_transform_compose_f32(
                        sulfur_transform_rotate_x_f32(phase * (0.4f + 0.2f * (float)i)),
                        sulfur_transform_scale_uniform_f32(scales[i]))));
            status = sulfur_graphics_draw_spatial(target, demo->cube, white,
                model, view, projection, depth);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_fill_rect(target, 20.0f, 20.0f, 170.0f,
            5.0f, (sulfur_graphics_color){0.95f, 0.75f, 0.30f, 1.0f});
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    draw_state *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (demo->cube != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(demo->cube);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    free(demo);
    return status;
}

const showcase_demo showcase_spatial = {.open = open_demo, .draw = draw_demo, .close = close_demo};
