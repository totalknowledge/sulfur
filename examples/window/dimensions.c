#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/showcase.h"

#include <stdlib.h>

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static sulfur_mat4f mesh_model(sulfur_vec3f position, float rotation, float scale)
{
    return sulfur_transform_compose_f32(
        sulfur_transform_translation_f32(position),
        sulfur_transform_compose_f32(
            sulfur_transform_rotate_y_f32(rotation),
            sulfur_transform_compose_f32(
                sulfur_transform_rotate_x_f32(rotation * 0.55f),
                sulfur_transform_scale_uniform_f32(scale))));
}

static sulfur_status draw_scene(sulfur_graphics_target *target,
                                sulfur_graphics_geometry *mesh,
                                sulfur_graphics_geometry *sprite,
                                sulfur_graphics_texture *image,
                                uint32_t mode, float phase)
{
    const uint32_t width = mode >= 3U ? 590U : 390U;
    const uint32_t height = 330U;
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const sulfur_graphics_color backgrounds[5] = {
        {0.12f, 0.20f, 0.29f, 1.0f},
        {0.17f, 0.14f, 0.28f, 1.0f},
        {0.11f, 0.21f, 0.22f, 1.0f},
        {0.13f, 0.16f, 0.27f, 1.0f},
        {0.16f, 0.14f, 0.22f, 1.0f},
    };
    sulfur_status status = sulfur_graphics_clear(target, backgrounds[mode]);
    if (status == SULFUR_STATUS_SUCCESS && mode == 0U) {
        status = sulfur_graphics_fill_rect(target, 52.0f, 76.0f, 286.0f, 196.0f,
            (sulfur_graphics_color){0.24f, 0.47f, 0.59f, 1.0f});
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target,
                -1.0f, 1.0f, -1.0f, 1.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_textured(target, sprite, image, NULL,
                SULFUR_GRAPHICS_FILTER_LINEAR, white);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && mode == 1U) {
        status = sulfur_graphics_set_orthographic(target,
            -1.0f, 1.0f, -1.0f, 1.0f);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_apply_transform(target,
                sulfur_transform_compose_f32(
                    sulfur_transform_translation_f32(
                        (sulfur_vec3f){-0.38f, 0.0f, 0.0f}),
                    sulfur_transform_rotate_z_f32(phase)));
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_textured(target, sprite, image, NULL,
                SULFUR_GRAPHICS_FILTER_LINEAR, white);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target,
                -1.0f, 1.0f, -1.0f, 1.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_apply_transform(target,
                sulfur_transform_compose_f32(
                    sulfur_transform_translation_f32(
                        (sulfur_vec3f){0.40f, 0.05f, 0.0f}),
                    sulfur_transform_compose_f32(
                        sulfur_transform_rotate_z_f32(-phase * 0.7f),
                        sulfur_transform_scale_uniform_f32(0.76f))));
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_textured(target, sprite, image, NULL,
                SULFUR_GRAPHICS_FILTER_LINEAR,
                (sulfur_graphics_color){0.55f, 0.87f, 1.0f, 0.88f});
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && mode >= 2U) {
        sulfur_mat4f projection;
        if (mode == 2U) {
            status = sulfur_transform_orthographic_f32(-3.2f, 3.2f,
                -2.7f, 2.7f, 0.1f, 30.0f, &projection);
        } else {
            status = sulfur_transform_perspective_f32(1.05f,
                (float)width / (float)height, 0.1f, 30.0f, &projection);
        }
        sulfur_mat4f view;
        if (mode == 2U) {
            view = sulfur_transform_compose_f32(
                sulfur_transform_translation_f32(
                    (sulfur_vec3f){0.0f, 0.0f, -8.0f}),
                sulfur_transform_compose_f32(
                    sulfur_transform_rotate_x_f32(0.6f),
                    sulfur_transform_rotate_y_f32(-0.75f)));
        } else if (mode == 3U) {
            view = sulfur_transform_compose_f32(
                sulfur_transform_translation_f32(
                    (sulfur_vec3f){0.0f, 0.0f, -7.0f}),
                sulfur_transform_rotate_y_f32(0.24f * sinf(phase)));
        } else {
            view = sulfur_transform_compose_f32(
                sulfur_transform_translation_f32(
                    (sulfur_vec3f){0.0f, 0.0f, -7.0f}),
                sulfur_transform_compose_f32(
                    sulfur_transform_rotate_x_f32(0.36f),
                    sulfur_transform_rotate_y_f32(-0.45f)));
        }
        const sulfur_graphics_depth_state opaque = {
            .test = true, .write = true,
            .cull = SULFUR_GRAPHICS_CULL_BACK,
            .clockwise_front = true,
        };
        if (mode == 2U) {
            for (uint32_t row = 0U; row < 3U && status == SULFUR_STATUS_SUCCESS; ++row) {
                for (uint32_t column = 0U; column < 3U &&
                     status == SULFUR_STATUS_SUCCESS; ++column) {
                    sulfur_mat4f model = mesh_model((sulfur_vec3f){
                        ((float)column - 1.0f) * 1.35f,
                        0.25f * (float)((row + column) % 2U),
                        ((float)row - 1.0f) * 1.35f},
                        0.0f, 0.54f);
                    status = sulfur_graphics_draw_spatial(target, mesh, white,
                        model, view, projection, opaque);
                }
            }
        } else {
            sulfur_mat4f model = mesh_model(
                (sulfur_vec3f){-0.35f, -0.2f, -0.8f}, phase * 0.5f, 1.18f);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_draw_spatial(target, mesh, white,
                    model, view, projection, opaque);
            }
            if (mode == 3U) {
                const sulfur_vec3f places[3] = {
                    {-1.15f, 0.15f, 0.85f},
                    {0.55f, -0.35f, 1.35f},
                    {1.25f, 0.48f, -0.1f},
                };
                const sulfur_graphics_depth_state sprite_depth = {
                    .test = true, .write = false,
                };
                for (size_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
                    sulfur_mat4f billboard = sulfur_transform_compose_f32(
                        sulfur_transform_translation_f32(places[i]),
                        sulfur_transform_compose_f32(
                            sulfur_transform_rotate_y_f32(-0.24f * sinf(phase)),
                            sulfur_transform_scale_uniform_f32(0.85f)));
                    status = sulfur_graphics_draw_spatial_textured(target, sprite,
                        image, NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white,
                        billboard, view, projection, sprite_depth);
                }
            } else if (status == SULFUR_STATUS_SUCCESS) {
                model = mesh_model((sulfur_vec3f){1.1f, 0.4f, 0.75f},
                    -phase * 0.75f, 0.68f);
                status = sulfur_graphics_draw_spatial(target, mesh, white,
                    model, view, projection, opaque);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && mode < 2U) {
        status = sulfur_graphics_set_mapping(target, sulfur_mat4f_identity());
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 0.0f, 0.0f,
            (float)width, 45.0f,
            (sulfur_graphics_color){0.06f, 0.08f, 0.13f, 0.92f});
    }
    const char *labels[5] = {
        "1  TRADITIONAL 2D  /  DIRECT",
        "2  TRANSFORMED 2D  /  DIRECT",
        "3  ISOMETRIC  /  BUFFERED",
        "4  SPATIAL SPRITES  /  VIRTUAL",
        "5  PERSPECTIVE 3D  /  DIRECT",
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, labels[mode],
            16.0f, 31.0f, 19.0f, (float)width - 32.0f, white);
    }
    if (status == SULFUR_STATUS_SUCCESS && mode == 4U) {
        status = sulfur_graphics_fill_rounded_rect(target,
            26.0f, 253.0f, 344.0f, 52.0f, 11.0f,
            (sulfur_graphics_color){0.05f, 0.08f, 0.14f, 0.94f});
    }
    if (status == SULFUR_STATUS_SUCCESS && mode == 4U) {
        status = sulfur_graphics_draw_text(target, "SCREEN OVERLAY ABOVE DEPTH",
            42.0f, 286.0f, 17.0f, 310.0f, white);
    }
    return status;
}

static sulfur_status render_scene(sulfur_pane *pane,
                                  sulfur_graphics_geometry *mesh,
                                  sulfur_graphics_geometry *sprite,
                                  sulfur_graphics_texture *image,
                                  uint32_t mode, float phase)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = draw_scene(target, mesh, sprite, image, mode, phase);
    sulfur_status end = sulfur_pane_frame_end(pane);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

typedef struct dimensions_demo {
    sulfur_graphics_geometry *mesh, *sprite, *screen;
    sulfur_graphics_texture *image, *virtual_image;
    sulfur_pane *virtual, *panes[5];
} dimensions_demo;

static const sulfur_pane_configuration configs[5] = {
        {.bounds = {20, 60, 390U, 330U}, .stacking_order = 1, .visible = true},
        {.bounds = {435, 60, 390U, 330U}, .stacking_order = 2, .visible = true},
        {.bounds = {850, 60, 390U, 330U}, .stacking_order = 3,
         .visible = true, .buffered = true},
        {.bounds = {20, 430, 590U, 330U}, .stacking_order = 4, .visible = true},
        {.bounds = {650, 430, 590U, 330U}, .stacking_order = 5, .visible = true},
    };

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    dimensions_demo *demo = calloc(1, sizeof(*demo));
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *state = demo;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    status = sulfur_pane_create_virtual(graphics, 590, 330, &demo->virtual);
    const float mesh_positions[8][3] = {
        {-1.0f, -1.0f, -1.0f}, {1.0f, -1.0f, -1.0f},
        {1.0f, 1.0f, -1.0f}, {-1.0f, 1.0f, -1.0f},
        {-1.0f, -1.0f, 1.0f}, {1.0f, -1.0f, 1.0f},
        {1.0f, 1.0f, 1.0f}, {-1.0f, 1.0f, 1.0f},
    };
    const float mesh_colors[8][4] = {
        {0.96f, 0.40f, 0.34f, 1.0f}, {0.98f, 0.77f, 0.34f, 1.0f},
        {0.37f, 0.90f, 0.54f, 1.0f}, {0.35f, 0.73f, 0.99f, 1.0f},
        {0.70f, 0.45f, 0.96f, 1.0f}, {0.98f, 0.51f, 0.68f, 1.0f},
        {0.45f, 0.85f, 0.91f, 1.0f}, {0.91f, 0.87f, 0.45f, 1.0f},
    };
    const uint32_t mesh_indices[36] = {
        0U, 2U, 1U, 0U, 3U, 2U,
        4U, 5U, 6U, 4U, 6U, 7U,
        0U, 1U, 5U, 0U, 5U, 4U,
        3U, 7U, 6U, 3U, 6U, 2U,
        1U, 2U, 6U, 1U, 6U, 5U,
        0U, 4U, 7U, 0U, 7U, 3U,
    };
    const sulfur_graphics_geometry_description mesh_desc = {
        .positions = &mesh_positions[0][0], .position_components = 3U,
        .vertex_count = 8U, .colors = &mesh_colors[0][0],
        .indices = mesh_indices, .index_count = 36U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const float sprite_positions[4][3] = {
        {-0.7f, -0.7f, 0.0f}, {0.7f, -0.7f, 0.0f},
        {0.7f, 0.7f, 0.0f}, {-0.7f, 0.7f, 0.0f},
    };
    const float sprite_uv[4][2] = {
        {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f},
    };
    const uint32_t quad_indices[6] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_description sprite_desc = {
        .positions = &sprite_positions[0][0], .position_components = 3U,
        .vertex_count = 4U, .texcoords = &sprite_uv[0][0],
        .indices = quad_indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const float screen_positions[4][2] = {
        {0.0f, 0.0f}, {590.0f, 0.0f},
        {590.0f, 330.0f}, {0.0f, 330.0f},
    };
    const sulfur_graphics_geometry_description screen_desc = {
        .positions = &screen_positions[0][0], .position_components = 2U,
        .vertex_count = 4U, .texcoords = &sprite_uv[0][0],
        .indices = quad_indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &mesh_desc, &demo->mesh);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &sprite_desc, &demo->sprite);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &screen_desc, &demo->screen);
    }
    uint8_t pixels[64U * 64U * 4U];
    for (uint32_t y = 0U; y < 64U; ++y) {
        for (uint32_t x = 0U; x < 64U; ++x) {
            int32_t dx = (int32_t)x - 32;
            int32_t dy = (int32_t)y - 32;
            int32_t distance = dx * dx + dy * dy;
            size_t offset = ((size_t)y * 64U + x) * 4U;
            pixels[offset] = distance < 700 ? 246U : 255U;
            pixels[offset + 1U] = distance < 700 ? 178U : 225U;
            pixels[offset + 2U] = distance < 700 ? 94U : 155U;
            pixels[offset + 3U] = distance < 900 ? 255U : 0U;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 64U, 64U, pixels, &demo->image);
    }
    for (unsigned i = 0; frame->window != NULL && i < 5 && status == SULFUR_STATUS_SUCCESS; ++i)
        status = showcase_create_pane(frame, &configs[i], 1260, 820, &demo->panes[i]);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_pane_get_texture(demo->virtual, &demo->virtual_image);
    return status;
}

static sulfur_status prepare_demo(void *state, const showcase_frame *frame)
{
    dimensions_demo *demo = state;
    return render_scene(demo->virtual, demo->mesh, demo->sprite, demo->image, 3, (float)frame->number * .016f);
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    dimensions_demo *demo = state;
    sulfur_status status = sulfur_graphics_clear(frame->target, (sulfur_graphics_color){.05f, .07f, .11f, 1.0f});
    if (status == SULFUR_STATUS_SUCCESS && frame->window == NULL) {
        status = sulfur_graphics_set_orthographic(frame->target, 0, 590, 0, 330);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_graphics_draw_textured(frame->target, demo->screen, demo->virtual_image, NULL,
                SULFUR_GRAPHICS_FILTER_LINEAR, (sulfur_graphics_color){1, 1, 1, 1});
    }
    return status;
}

static sulfur_status draw_panes(void *state, const showcase_frame *frame)
{
    dimensions_demo *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const float phase = (float)frame->number * .016f;
    for (unsigned i = 0; i < 5 && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = showcase_position_pane(frame, demo->panes[i], configs[i].bounds, 1260, 820);
        if (status != SULFUR_STATUS_SUCCESS) break;
        if (i != 3) {
            status = render_scene(demo->panes[i], demo->mesh, demo->sprite, demo->image, i, phase);
            continue;
        }
        sulfur_graphics_target *target = NULL;
        status = sulfur_pane_frame_begin(demo->panes[i], &target);
        if (status != SULFUR_STATUS_SUCCESS) break;
        status = sulfur_graphics_set_orthographic(target, 0, 590, 0, 330);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_graphics_draw_textured(target, demo->screen, demo->virtual_image, NULL,
                SULFUR_GRAPHICS_FILTER_LINEAR, (sulfur_graphics_color){1, 1, 1, 1});
        const sulfur_status end = sulfur_pane_frame_end(demo->panes[i]);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    dimensions_demo *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0; i < 5; ++i) sulfur_pane_destroy(demo->panes[i]);
    sulfur_pane_destroy(demo->virtual);
    if (demo->screen != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(demo->screen);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (demo->sprite != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(demo->sprite);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (demo->mesh != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(demo->mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (demo->image != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(demo->image);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    free(demo);
    return status;
}

const showcase_demo showcase_dimensions = {
    .open = open_demo, .draw = draw_demo, .close = close_demo, .prepare = prepare_demo, .draw_panes = draw_panes,
};
