#include "examples/graphics/showcase.h"
#include <stdlib.h>

typedef struct draw_state {
    sulfur_graphics_geometry *geometry[4];
    sulfur_graphics_texture *texture;
} draw_state;

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    draw_state *demo = calloc(1, sizeof(*demo));
    *state = demo;
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const float rectangle[] = {80.0f, 85.0f, 385.0f, 85.0f,
                               385.0f, 270.0f, 80.0f, 270.0f};
    const float star[] = {690.0f, 65.0f, 728.0f, 142.0f, 815.0f, 153.0f,
                          752.0f, 215.0f, 767.0f, 300.0f, 690.0f, 260.0f,
                          613.0f, 300.0f, 628.0f, 215.0f, 565.0f, 153.0f,
                          652.0f, 142.0f};
    const float concave[] = {95.0f, 365.0f, 400.0f, 350.0f,
                             350.0f, 420.0f, 280.0f, 405.0f,
                             370.0f, 545.0f, 175.0f, 575.0f,
                             210.0f, 460.0f, 95.0f, 510.0f};
    const float holed[] = {545.0f, 355.0f, 875.0f, 355.0f,
                           875.0f, 575.0f, 545.0f, 575.0f,
                           645.0f, 420.0f, 645.0f, 510.0f,
                           775.0f, 510.0f, 775.0f, 420.0f};
    const uint32_t rectangle_counts[] = {4U};
    const uint32_t star_counts[] = {10U};
    const uint32_t concave_counts[] = {8U};
    const uint32_t holed_counts[] = {4U, 4U};
    const sulfur_graphics_polygon_description polygons[4] = {
        {.positions = rectangle, .contour_vertex_counts = rectangle_counts,
         .contour_count = 1U},
        {.positions = star, .contour_vertex_counts = star_counts,
         .contour_count = 1U, .generate_texcoords = true},
        {.positions = concave, .contour_vertex_counts = concave_counts,
         .contour_count = 1U},
        {.positions = holed, .contour_vertex_counts = holed_counts,
         .contour_count = 2U},
    };
    for (uint32_t i = 0U; i < 4U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_graphics_polygon_create(graphics, &polygons[i], &demo->geometry[i]);
    }
    uint8_t pixels[16U * 16U * 4U];
    for (uint32_t y = 0U; y < 16U; ++y) {
        for (uint32_t x = 0U; x < 16U; ++x) {
            size_t offset = ((size_t)y * 16U + x) * 4U;
            bool light = ((x / 4U + y / 4U) % 2U) == 0U;
            pixels[offset] = light ? 255U : 42U;
            pixels[offset + 1U] = light ? 195U : 90U;
            pixels[offset + 2U] = light ? 85U : 210U;
            pixels[offset + 3U] = 255U;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 16U, 16U, pixels, &demo->texture);
    }
    return status;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    const draw_state *demo = state;
    sulfur_graphics_target *target = frame->target;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.07f, 0.10f, 0.15f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0, 960, 0, 640);
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_draw(target, demo->geometry[0],
            (sulfur_graphics_color){0.25f, 0.65f, 0.95f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_draw_textured(target, demo->geometry[1], demo->texture, NULL,
            SULFUR_GRAPHICS_FILTER_LINEAR,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_draw(target, demo->geometry[2],
            (sulfur_graphics_color){0.95f, 0.43f, 0.38f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_draw(target, demo->geometry[3],
            (sulfur_graphics_color){0.40f, 0.86f, 0.57f, 1.0f});
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    draw_state *demo = state;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < 4U; ++i) {
        if (demo->geometry[i] != NULL) {
            sulfur_status destroyed = sulfur_graphics_geometry_destroy(demo->geometry[i]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = destroyed;
            }
        }
    }
    if (demo->texture != NULL) {
        sulfur_status destroyed = sulfur_graphics_texture_destroy(demo->texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    free(demo);
    return status;
}

const showcase_demo showcase_polygons = {.open = open_demo, .draw = draw_demo, .close = close_demo};
