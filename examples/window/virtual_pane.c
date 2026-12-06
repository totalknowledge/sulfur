#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/showcase.h"

#include <stdlib.h>

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static sulfur_status draw_transformed(sulfur_graphics_target *target,
                                      sulfur_graphics_geometry *quad,
                                      sulfur_graphics_texture *texture,
                                      sulfur_graphics_filter filter,
                                      float x, float y, float scale_x, float scale_y,
                                      float angle, sulfur_graphics_color color)
{
    sulfur_mat4f transform = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){x, y, 0.0f}),
        sulfur_transform_compose_f32(
            sulfur_transform_rotate_z_f32(angle),
            sulfur_transform_scale_f32((sulfur_vec3f){scale_x, scale_y, 1.0f})));
    sulfur_status status = sulfur_graphics_set_mapping(target, transform);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, quad, texture, NULL, filter, color);
    }
    return status;
}

typedef struct virtual_demo {
    sulfur_pane *scene_pane, *composite_pane;
    sulfur_graphics_geometry *spinner, *quad;
    sulfur_graphics_texture *scene_tex, *composite_tex;
} virtual_demo;

static const sulfur_graphics_color white = {1, 1, 1, 1};

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    virtual_demo *demo = calloc(1, sizeof(*demo));
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *state = demo;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 256U, 256U, &demo->scene_pane);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 256U, 256U, &demo->composite_pane);
    }

    const float spinner_pos[] = {
        0.0f, -0.75f,
        0.65f, 0.55f,
        -0.65f, 0.55f,
    };
    const float spinner_colors[] = {
        1.0f, 0.35f, 0.30f, 1.0f,
        0.25f, 0.92f, 0.62f, 1.0f,
        0.28f, 0.62f, 1.0f, 1.0f,
    };
    const sulfur_graphics_geometry_desc spinner_desc = {
        .positions = spinner_pos,
        .position_components = 2U,
        .vertex_count = 3U,
        .colors = spinner_colors,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const float quad_pos[] = {
        -90.0f, -90.0f,
         90.0f, -90.0f,
         90.0f,  90.0f,
        -90.0f,  90.0f,
    };
    const float quad_uv[] = {
        0.0f, 0.0f,
        1.0f, 0.0f,
        1.0f, 1.0f,
        0.0f, 1.0f,
    };
    const uint32_t quad_indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_desc quad_desc = {
        .positions = quad_pos,
        .position_components = 2U,
        .vertex_count = 4U,
        .texcoords = quad_uv,
        .indices = quad_indices,
        .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &spinner_desc, &demo->spinner);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &demo->quad);
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_texture(demo->scene_pane, &demo->scene_tex);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_texture(demo->composite_pane, &demo->composite_tex);
    }
    return status;
}

static sulfur_status prepare_demo(void *state, const showcase_frame *frame)
{
    virtual_demo *demo = state;
    const float angle = (float)frame->number * .03f;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_graphics_target *target = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(demo->scene_pane, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.11f, 0.15f, 0.24f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_stroke_rect(target, 6.0f, 6.0f, 244.0f, 244.0f, 4.0f,
            (sulfur_graphics_color){0.45f, 0.72f, 1.0f, 0.9f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, -1.0f, 1.0f, -1.0f, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_apply_transform(target,
            sulfur_transform_rotate_z_f32(angle));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(target, demo->spinner, white);
    }
    if (target != NULL) {
        const sulfur_status end = sulfur_pane_frame_end(demo->scene_pane);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
        target = NULL;
    }

    /* 2. Composite demo->scene_pane into a second virtual pane (virtual -> virtual). */
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(demo->composite_pane, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.06f, 0.12f, 0.10f, 0.85f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_transformed(target, demo->quad, demo->scene_tex,
            SULFUR_GRAPHICS_FILTER_LINEAR, 128.0f, 128.0f, 1.05f, 1.05f,
            -angle * 0.5f, (sulfur_graphics_color){0.85f, 1.0f, 0.90f, 1.0f});
    }
    if (target != NULL) {
        const sulfur_status end = sulfur_pane_frame_end(demo->composite_pane);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
        target = NULL;
    }

    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    virtual_demo *demo = state;
    sulfur_graphics_target *target = frame->target;
    const float angle = (float)frame->number * .03f;
    sulfur_status status = sulfur_graphics_clear(target, (sulfur_graphics_color){.05f, .07f, .11f, 1});
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_graphics_set_orthographic(target, 0, 960, 0, 640);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_transformed(target, demo->quad, demo->scene_tex,
            SULFUR_GRAPHICS_FILTER_NEAREST, 200.0f, 200.0f, 1.0f, 1.0f, 0.0f, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_transformed(target, demo->quad, demo->scene_tex,
            SULFUR_GRAPHICS_FILTER_LINEAR, 480.0f, 220.0f, 1.25f, 0.85f,
            0.35f * sinf(angle), (sulfur_graphics_color){1.0f, 0.92f, 0.85f, 0.95f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_transformed(target, demo->quad, demo->composite_tex,
            SULFUR_GRAPHICS_FILTER_LINEAR, 760.0f, 240.0f, 1.1f, 1.1f,
            0.2f, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_transformed(target, demo->quad, demo->scene_tex,
            SULFUR_GRAPHICS_FILTER_LINEAR, 340.0f, 470.0f, 1.6f, 0.7f,
            -0.15f, (sulfur_graphics_color){0.75f, 0.90f, 1.0f, 0.80f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_transformed(target, demo->quad, demo->composite_tex,
            SULFUR_GRAPHICS_FILTER_NEAREST, 660.0f, 470.0f, 0.9f, 0.9f,
            angle * 0.25f, white);
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    virtual_demo *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (demo->quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(demo->quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (demo->spinner != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(demo->spinner);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_pane_destroy(demo->composite_pane);
    sulfur_pane_destroy(demo->scene_pane);
    free(demo);
    return status;
}

const showcase_demo showcase_virtual_pane = {
    .open = open_demo, .draw = draw_demo, .close = close_demo, .prepare = prepare_demo,
};
