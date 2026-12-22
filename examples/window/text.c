#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/showcase.h"

#include <stdlib.h>

#include <sulfur/graphics.h>
#include <sulfur/math/matrix.h>
#include <sulfur/math/transform.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static sulfur_status load_font_file(sulfur_graphics_context *graphics,
                                    const char *path,
                                    sulfur_graphics_font **font)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    long length = ftell(file);
    if (length <= 0L || length > 16L * 1024L * 1024L ||
        fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint8_t *bytes = malloc((size_t)length);
    if (bytes == NULL) {
        fclose(file);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    size_t read_bytes = fread(bytes, 1U, (size_t)length, file);
    fclose(file);
    sulfur_status status = read_bytes == (size_t)length
        ? sulfur_graphics_font_create(graphics, bytes, (size_t)length, font)
        : SULFUR_STATUS_INITIALIZATION_FAILED;
    free(bytes);
    return status;
}

static sulfur_mat4f rotate_around(float pivot_x, float pivot_y, float radians)
{
    sulfur_mat4f to_origin = sulfur_transform_translation_f32(
        (sulfur_vec3f){-pivot_x, -pivot_y, 0.0f});
    sulfur_mat4f rotation = sulfur_transform_rotate_z_f32(radians);
    sulfur_mat4f back = sulfur_transform_translation_f32(
        (sulfur_vec3f){pivot_x, pivot_y, 0.0f});
    return sulfur_mat4f_multiply(back, sulfur_mat4f_multiply(rotation, to_origin));
}

typedef struct text_demo {
    sulfur_graphics_font *owned_font, *font;
    sulfur_graphics_geometry *backdrop_quad;
    sulfur_graphics_texture *backdrop_texture;
    sulfur_pane *back_pane, *front_pane;
    float title_width;
} text_demo;

static const char *const headline = "Sulfur Text — Café • π ≈ 3.14";

static const sulfur_pane_configuration back_config = {
        .bounds = {.x = 48, .y = 280, .width = 500U, .height = 310U},
        .stacking_order = 1,
        .visible = true,
    };
static const sulfur_pane_configuration front_config = {
        .bounds = {.x = 420, .y = 330, .width = 490U, .height = 270U},
        .stacking_order = 2,
        .visible = true,
    };

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    text_demo *demo = calloc(1, sizeof(*demo));
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *state = demo;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        if (frame->font_path != NULL) {
            status = load_font_file(graphics, frame->font_path, &demo->owned_font);
            demo->font = demo->owned_font;
        } else {
            status = sulfur_graphics_get_default_font(graphics, &demo->font);
        }
    }

    uint8_t pixels[64U * 64U * 4U];
    for (uint32_t y = 0U; y < 64U; ++y) {
        for (uint32_t x = 0U; x < 64U; ++x) {
            size_t offset = ((size_t)y * 64U + x) * 4U;
            bool stripe = ((x + y) / 8U) % 2U == 0U;
            pixels[offset] = stripe ? 38U : 28U;
            pixels[offset + 1U] = (uint8_t)(48U + y);
            pixels[offset + 2U] = (uint8_t)(88U + x * 2U);
            pixels[offset + 3U] = 255U;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 64U, 64U, pixels,
                                                &demo->backdrop_texture);
    }
    const float quad_positions[] = {
        36.0f, 32.0f, 924.0f, 32.0f, 924.0f, 250.0f, 36.0f, 250.0f,
    };
    const float quad_uvs[] = {
        0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f,
    };
    const uint32_t quad_indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_description quad_desc = {
        .positions = quad_positions,
        .position_components = 2U,
        .vertex_count = 4U,
        .texcoords = quad_uvs,
        .indices = quad_indices,
        .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &demo->backdrop_quad);
    }


    if (frame->window != NULL && status == SULFUR_STATUS_SUCCESS)
        status = showcase_create_pane(frame, &back_config, 960, 640, &demo->back_pane);
    if (frame->window != NULL && status == SULFUR_STATUS_SUCCESS)
        status = showcase_create_pane(frame, &front_config, 960, 640, &demo->front_pane);
    sulfur_graphics_font_metrics title_metrics = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_font_get_metrics(demo->font, 36.0f, &title_metrics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_font_measure(demo->font, headline, 36.0f, &demo->title_width);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("Rendered headline width: %.2f px (line height %.2f px). \n",
               demo->title_width, title_metrics.line_height);
    }

    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    text_demo *demo = state;
    sulfur_graphics_target *target = frame->target;
    sulfur_status status = sulfur_graphics_clear(target, (sulfur_graphics_color){.06f, .08f, .12f, 1});
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_graphics_set_orthographic(target, 0, 960, 0, 640);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, demo->backdrop_quad,
            demo->backdrop_texture, NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 64.0f, 108.0f,
            demo->title_width, 3.0f,
            (sulfur_graphics_color){0.98f, 0.78f, 0.30f, 0.85f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(target, demo->font, headline,
            64.0f, 100.0f, 36.0f, 0.0f, SULFUR_GRAPHICS_TEXT_LEFT,
            (sulfur_graphics_color){0.98f, 0.99f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(target, demo->font,
            "Centered text over textured geometry (50% opacity)",
            36.0f, 165.0f, 20.0f, 888.0f, SULFUR_GRAPHICS_TEXT_CENTER,
            (sulfur_graphics_color){0.95f, 0.90f, 0.65f, 0.55f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(target, demo->font,
            "Right-aligned caption at 15px",
            36.0f, 215.0f, 15.0f, 864.0f, SULFUR_GRAPHICS_TEXT_RIGHT,
            (sulfur_graphics_color){0.72f, 0.92f, 1.0f, 0.92f});
    }

    return status;
}

static sulfur_status draw_panes(void *state, const showcase_frame *frame)
{
    text_demo *demo = state;
    const float angle = (float)frame->number * .025f;
    sulfur_status status = showcase_position_pane(frame, demo->back_pane, back_config.bounds, 960, 640);
    sulfur_graphics_target *pane_target = NULL;
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_pane_frame_begin(demo->back_pane, &pane_target);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_graphics_set_orthographic(pane_target, 0, 500, 0, 310);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(pane_target,
            (sulfur_graphics_color){0.11f, 0.14f, 0.21f, 0.95f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_stroke_rect(pane_target, 1.0f, 1.0f,
            498.0f, 308.0f, 2.0f,
            (sulfur_graphics_color){0.35f, 0.65f, 0.95f, 0.85f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(pane_target, demo->font,
            "Back Pane: Sizes & Alignment", 20.0f, 44.0f, 24.0f, 0.0f,
            SULFUR_GRAPHICS_TEXT_LEFT,
            (sulfur_graphics_color){0.55f, 0.85f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(pane_target, demo->font,
            "Small 13px crisp Vulkan glyph coverage", 20.0f, 84.0f, 13.0f, 0.0f,
            SULFUR_GRAPHICS_TEXT_LEFT,
            (sulfur_graphics_color){0.86f, 0.90f, 0.96f, 0.95f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(pane_target, demo->font,
            "Truncated text with max width ellipsis demonstration",
            20.0f, 126.0f, 18.0f, 260.0f, SULFUR_GRAPHICS_TEXT_LEFT,
            (sulfur_graphics_color){0.98f, 0.62f, 0.45f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_mapping(pane_target,
            rotate_around(185.0f, 225.0f, -0.22f));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(pane_target, demo->font,
            "Rotated Static Label", 185.0f, 225.0f, 22.0f, 0.0f,
            SULFUR_GRAPHICS_TEXT_CENTER,
            (sulfur_graphics_color){0.52f, 0.95f, 0.65f, 0.95f});
    }
    if (pane_target != NULL) {
        const sulfur_status end = sulfur_pane_frame_end(demo->back_pane);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
        pane_target = NULL;
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = showcase_position_pane(frame, demo->front_pane, front_config.bounds, 960, 640);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_pane_frame_begin(demo->front_pane, &pane_target);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_graphics_set_orthographic(pane_target, 0, 490, 0, 270);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(pane_target,
            (sulfur_graphics_color){0.17f, 0.12f, 0.22f, 0.92f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_stroke_rect(pane_target, 1.0f, 1.0f,
            488.0f, 268.0f, 2.0f,
            (sulfur_graphics_color){0.92f, 0.52f, 0.85f, 0.90f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(pane_target, demo->font,
            "Overlapping Front Pane", 24.0f, 42.0f, 24.0f, 442.0f,
            SULFUR_GRAPHICS_TEXT_CENTER,
            (sulfur_graphics_color){1.0f, 0.82f, 0.96f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_mapping(pane_target,
            rotate_around(245.0f, 155.0f, sinf(angle) * 0.45f));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(pane_target, demo->font,
            "Animated Rotation & Caching", 245.0f, 155.0f, 26.0f, 0.0f,
            SULFUR_GRAPHICS_TEXT_CENTER,
            (sulfur_graphics_color){1.0f, 0.85f, 0.35f, 1.0f});
    }
    if (pane_target != NULL) {
        const sulfur_status end = sulfur_pane_frame_end(demo->front_pane);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    text_demo *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_pane_destroy(demo->front_pane);
    sulfur_pane_destroy(demo->back_pane);
    if (demo->owned_font != NULL) {
        sulfur_status destroyed = sulfur_graphics_font_destroy(demo->owned_font);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    if (demo->backdrop_quad != NULL) {
        sulfur_status destroyed = sulfur_graphics_geometry_destroy(demo->backdrop_quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    if (demo->backdrop_texture != NULL) {
        sulfur_status destroyed = sulfur_graphics_texture_destroy(demo->backdrop_texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    free(demo);
    return status;
}

const showcase_demo showcase_text = {
    .open = open_demo, .draw = draw_demo, .close = close_demo, .draw_panes = draw_panes,
};
