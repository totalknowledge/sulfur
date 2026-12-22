#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/showcase.h"

#include <stdlib.h>

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <time.h>

static void make_atlas(uint8_t pixels[128U * 128U * 4U], uint32_t tick)
{
    for (uint32_t y = 0U; y < 128U; ++y) {
        for (uint32_t x = 0U; x < 128U; ++x) {
            uint8_t *pixel = &pixels[((size_t)y * 128U + x) * 4U];
            uint32_t local_x = x % 64U;
            uint32_t local_y = y % 64U;
            if (y < 64U && x < 64U) {
                bool light = ((local_x / 8U) + (local_y / 8U)) % 2U == 0U;
                pixel[0] = light ? 255U : 25U;
                pixel[1] = light ? 188U : 67U;
                pixel[2] = light ? 76U : 156U;
                pixel[3] = 255U;
            } else if (y < 64U) {
                pixel[0] = (uint8_t)(local_x * 4U);
                pixel[1] = (uint8_t)(local_y * 4U);
                pixel[2] = 235U;
                pixel[3] = 255U;
            } else if (x < 64U) {
                int32_t dx = (int32_t)local_x - 31;
                int32_t dy = (int32_t)local_y - 31;
                int32_t radius = dx * dx + dy * dy;
                pixel[0] = 255U;
                pixel[1] = 100U;
                pixel[2] = 174U;
                pixel[3] = radius < 27 * 27 ? (uint8_t)(radius > 21 * 21
                    ? (27 * 27 - radius) * 255 / (27 * 27 - 21 * 21) : 255) : 0U;
            } else {
                bool band = ((local_x + tick) / 7U + local_y / 10U) % 2U == 0U;
                pixel[0] = band ? 89U : 40U;
                pixel[1] = band ? 240U : 98U;
                pixel[2] = band ? 207U : 151U;
                pixel[3] = band ? 220U : 110U;
            }
        }
    }
}

static sulfur_status draw_at(sulfur_graphics_target *target,
                             sulfur_graphics_geometry *geometry,
                             sulfur_graphics_texture *texture,
                             sulfur_graphics_image_region region,
                             sulfur_graphics_filter filter,
                             float x, float y, sulfur_graphics_color color)
{
    sulfur_status status = sulfur_graphics_set_mapping(target,
        sulfur_transform_translation_f32((sulfur_vec3f){x, y, 0.0f}));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, geometry, texture,
                                               &region, filter, color);
    }
    return status;
}

typedef struct texture_demo {
    sulfur_graphics_texture *texture;
    sulfur_graphics_geometry *quad, *triangle;
} texture_demo;

static const sulfur_graphics_image_region animated = {64U, 64U, 64U, 64U};

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    texture_demo *demo = calloc(1, sizeof(*demo));
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *state = demo;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    uint8_t pixels[128U * 128U * 4U];
    make_atlas(pixels, 0U);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 128U, 128U,
                                                pixels, &demo->texture);
    }
    const float quad_positions[] = {0.0f, 0.0f, 180.0f, 0.0f,
                                    180.0f, 180.0f, 0.0f, 180.0f};
    const float quad_uv[] = {0.0f, 0.0f, 1.0f, 0.0f,
                             1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t quad_indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_description quad_desc = {
        .positions = quad_positions,
        .position_components = 2U,
        .vertex_count = 4U,
        .texcoords = quad_uv,
        .indices = quad_indices,
        .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &demo->quad);
    }
    const float triangle_positions[] = {0.0f, 170.0f, 90.0f, 0.0f,
                                        180.0f, 170.0f};
    const float triangle_uv[] = {0.0f, 1.0f, 0.5f, 0.0f, 1.0f, 1.0f};
    const sulfur_graphics_geometry_description triangle_desc = {
        .positions = triangle_positions,
        .position_components = 2U,
        .vertex_count = 3U,
        .texcoords = triangle_uv,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &triangle_desc, &demo->triangle);
    }
    return status;
}

static sulfur_status prepare_demo(void *state, const showcase_frame *frame)
{
    texture_demo *demo = state;
    const uint32_t tick = frame->number;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    uint8_t pixels[128U * 128U * 4U];
    if (tick % 8U == 0U) {
        make_atlas(pixels, tick / 4U);
        uint8_t update[64U * 64U * 4U];
        for (uint32_t y = 0U; y < 64U; ++y) {
            for (uint32_t x = 0U; x < 64U; ++x) {
                size_t source = ((size_t)(y + 64U) * 128U + x + 64U) * 4U;
                size_t destination = ((size_t)y * 64U + x) * 4U;
                for (size_t channel = 0U; channel < 4U; ++channel) {
                    update[destination + channel] = pixels[source + channel];
                }
            }
        }
        status = sulfur_graphics_texture_update(demo->texture, animated, update);
    }
    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    texture_demo *demo = state;
    sulfur_graphics_target *target = frame->target;
    const uint32_t tick = frame->number;
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const sulfur_graphics_image_region checker = {0U, 0U, 64U, 64U};
    const sulfur_graphics_image_region gradient = {64U, 0U, 64U, 64U};
    const sulfur_graphics_image_region sprite = {0U, 64U, 64U, 64U};
    sulfur_status status = sulfur_graphics_clear(target, (sulfur_graphics_color){.13f, .17f, .25f, 1});
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_graphics_set_orthographic(target, 0, 960, 0, 540);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_at(target, demo->quad, demo->texture, checker,
            SULFUR_GRAPHICS_FILTER_NEAREST, 35.0f, 35.0f, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_at(target, demo->quad, demo->texture, checker,
            SULFUR_GRAPHICS_FILTER_LINEAR, 250.0f, 35.0f, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_at(target, demo->triangle, demo->texture, gradient,
            SULFUR_GRAPHICS_FILTER_LINEAR, 55.0f, 245.0f, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_at(target, demo->triangle, demo->texture, animated,
            SULFUR_GRAPHICS_FILTER_NEAREST, 270.0f, 245.0f, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_at(target, demo->quad, demo->texture, sprite,
            SULFUR_GRAPHICS_FILTER_LINEAR,
            525.0f + 20.0f * sinf((float)tick * 0.025f), 25.0f, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_at(target, demo->triangle, demo->texture, sprite,
            SULFUR_GRAPHICS_FILTER_LINEAR, 655.0f, 165.0f,
            (sulfur_graphics_color){0.7f, 0.9f, 1.0f, 0.8f});
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    texture_demo *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (demo->triangle != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(demo->triangle);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (demo->quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(demo->quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (demo->texture != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(demo->texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    free(demo);
    return status;
}

const showcase_demo showcase_textures = {
    .open = open_demo, .draw = draw_demo, .close = close_demo, .prepare = prepare_demo,
};
