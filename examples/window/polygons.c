#define _POSIX_C_SOURCE 200809L

#include "tests/integration/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <stdio.h>
#include <time.h>

int main(int argc, char **argv)
{
    uint32_t frames;
    if (!sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: polygons [--frames N]\n", stderr);
        return 2;
    }
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_geometry *geometry[4] = {0};
    sulfur_graphics_texture *texture = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur Polygons";
    config.width = 960U;
    config.height = 640U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &graphics);
    }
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
    const sulfur_graphics_polygon_desc polygons[4] = {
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
        status = sulfur_graphics_polygon_create(graphics, &polygons[i], &geometry[i]);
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
        status = sulfur_graphics_texture_create(graphics, 16U, 16U, pixels, &texture);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("Polygon geometry was generated once; close the window to exit.");
    }
    const struct timespec delay = {.tv_nsec = 16000000L};
    uint32_t presented = 0U;
    sulfur_window_info previous = {0};
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) &&
        (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        sulfur_window_info info;
        if (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
            status = sulfur_window_get_info(window, &info);
        }
        if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
            break;
        }
        if (info.minimized || (frames == 0U && presented != 0U &&
            info.logical_width == previous.logical_width && info.logical_height == previous.logical_height &&
            info.display_scale == previous.display_scale)) {
            status = sulfur_window_wait_events(context);
            continue;
        }
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.07f, 0.10f, 0.15f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_draw(target, geometry[0],
                (sulfur_graphics_color){0.25f, 0.65f, 0.95f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_draw_textured(target, geometry[1], texture, NULL,
                SULFUR_GRAPHICS_FILTER_LINEAR,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_draw(target, geometry[2],
                (sulfur_graphics_color){0.95f, 0.43f, 0.38f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_draw(target, geometry[3],
                (sulfur_graphics_color){0.40f, 0.86f, 0.57f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_window_frame_end(window);
            if (status == SULFUR_STATUS_SUCCESS) {
                previous = info;
                ++presented;
            }
        }
        (void)nanosleep(&delay, NULL);
    }
    sulfur_window_destroy(window);
    for (uint32_t i = 0U; i < 4U; ++i) {
        if (geometry[i] != NULL) {
            sulfur_status destroyed = sulfur_graphics_geometry_destroy(geometry[i]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = destroyed;
            }
        }
    }
    if (texture != NULL) {
        sulfur_status destroyed = sulfur_graphics_texture_destroy(texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Polygon example failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
