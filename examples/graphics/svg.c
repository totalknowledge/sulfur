#define _POSIX_C_SOURCE 200809L

#include "examples/visual_example.h"

#include <sulfur/graphics_svg.h>
#include <sulfur/window.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static bool unavailable(sulfur_status status)
{
    return status == SULFUR_STATUS_NO_VULKAN_IMPLEMENTATION ||
           status == SULFUR_STATUS_NO_PHYSICAL_DEVICES ||
           status == SULFUR_STATUS_UNSUPPORTED_VULKAN_VERSION;
}

static int run_window_example(const char *icon_markup, uint32_t max_frames)
{
    sulfur_svg *icon = NULL;
    sulfur_svg *artwork = NULL;
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *base = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_texture *icon_texture = NULL;
    sulfur_graphics_texture *artwork_texture = NULL;
    uint32_t artwork_width = 0U;
    uint32_t artwork_height = 0U;
    uint32_t presented = 0U;
    sulfur_status status = sulfur_svg_load_string(icon_markup, &icon);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_file("examples/format/sample.svg", &artwork);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_create(&context);
    }
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur SVG";
    config.width = 640U;
    config.height = 480U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_get_default_pane(window, &base);
    }
    const float positions[] = {0.0f, 0.0f, 160.0f, 0.0f, 160.0f, 120.0f, 0.0f, 120.0f};
    const float texcoords[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    sulfur_graphics_geometry_desc desc = {
        .positions = positions, .position_components = 2U,
        .vertex_count = 4U, .texcoords = texcoords,
        .indices = indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &desc, &quad);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create_from_svg(graphics, icon, 64U,
            64U, &icon_texture);
    }
    const char css[] = ".theme { fill: #42d6b4 !important; }";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_set_stylesheet(icon, css, sizeof(css) - 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_update_from_svg(icon_texture,
            (sulfur_graphics_image_region){.width = 64U, .height = 64U}, icon);
    }
    const struct timespec delay = {.tv_nsec = 16000000L};
    sulfur_window_info previous = {0};
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
        status = sulfur_window_poll_events(context);
        if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
            break;
        }
        sulfur_window_info info = {0};
        status = sulfur_window_get_info(window, &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (info.minimized || info.logical_width == 0U || info.logical_height == 0U ||
            (max_frames == 0U && presented != 0U && info.logical_width == previous.logical_width &&
                info.logical_height == previous.logical_height && info.display_scale == previous.display_scale)) {
            status = sulfur_window_wait_events(context);
            continue;
        }
        double scaled_width = 160.0 * info.display_scale;
        double scaled_height = 120.0 * info.display_scale;
        if (scaled_width < 1.0 || scaled_height < 1.0 ||
            scaled_width > 16384.0 || scaled_height > 16384.0) {
            status = SULFUR_STATUS_INVALID_RANGE;
            break;
        }
        uint32_t next_width = (uint32_t)(scaled_width + 0.5);
        uint32_t next_height = (uint32_t)(scaled_height + 0.5);
        if (next_width != artwork_width || next_height != artwork_height) {
            sulfur_graphics_texture *next = NULL;
            status = sulfur_graphics_texture_create_from_svg(graphics, artwork,
                next_width, next_height, &next);
            if (status == SULFUR_STATUS_SUCCESS) {
                if (artwork_texture != NULL) {
                    status = sulfur_graphics_texture_destroy(artwork_texture);
                }
                if (status == SULFUR_STATUS_SUCCESS) {
                    artwork_texture = next;
                    artwork_width = next_width;
                    artwork_height = next_height;
                    printf("display_scale=%.2f SVG raster=%u x %u\n",
                           info.display_scale, artwork_width, artwork_height);
                } else {
                    (void)sulfur_graphics_texture_destroy(next);
                }
            }
        }
        sulfur_graphics_target *target = NULL;
        bool frame_active = false;
        bool pane_active = false;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
            frame_active = status == SULFUR_STATUS_SUCCESS;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(base, &target);
            pane_active = status == SULFUR_STATUS_SUCCESS;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.08f, 0.10f, 0.15f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target, 0.0f,
                (float)info.logical_width, 0.0f, (float)info.logical_height);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_mapping(target,
                sulfur_transform_translation_f32((sulfur_vec3f){40.0f, 80.0f, 0.0f}));
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_textured(target, quad,
                artwork_texture, NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_mapping(target,
                sulfur_transform_translation_f32((sulfur_vec3f){250.0f, 80.0f, 0.0f}));
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_textured(target, quad,
                icon_texture, NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
        }
        if (pane_active) {
            sulfur_status end = sulfur_pane_frame_end(base);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
        if (frame_active) {
            sulfur_status end = sulfur_window_frame_end(window);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                previous = info;
                if (++presented == max_frames) {
                    break;
                }
            }
        }
        (void)nanosleep(&delay, NULL);
    }
    if (presented > 0U) {
        printf("Presented %u SVG frames\n", presented);
    }
    sulfur_window_destroy(window);
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (icon_texture != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(icon_texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (artwork_texture != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(artwork_texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_window_context_destroy(context);
    sulfur_svg_destroy(artwork);
    sulfur_svg_destroy(icon);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "SVG window example failed: %d\n", status);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *icon_markup =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 64 64'>"
        "<circle id='icon' class='theme' cx='32' cy='32' r='27' "
        "fill='#ffb540' stroke='#ffffff' stroke-width='3'/></svg>";
    if (argc != 2 || strcmp(argv[1], "--headless") != 0) {
        uint32_t frames;
        if (sulfur_example_frame_options(argc, argv, &frames) ||
            (argc == 4 && strcmp(argv[1], "--window") == 0 && strcmp(argv[2], "--frames") == 0 &&
                sulfur_example_parse_frames(argv[3], &frames))) {
            return run_window_example(icon_markup, frames);
        }
        fputs("Usage: svg [--window] [--frames N] | --headless\n", stderr);
        return 1;
    }
    sulfur_svg *icon = NULL;
    sulfur_svg *artwork = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_texture *icon_texture = NULL;
    sulfur_graphics_texture *artwork_texture = NULL;
    sulfur_graphics_sprite_geometry *sprite = NULL;
    sulfur_status status = sulfur_svg_load_string(icon_markup, &icon);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_file("examples/format/sample.svg", &artwork);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_context_create(&graphics);
    }
    if (unavailable(status)) {
        puts("SKIP: no Vulkan graphics device is available");
        sulfur_svg_destroy(artwork);
        sulfur_svg_destroy(icon);
        return 0;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 512U, 256U,
                                                          &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create_from_svg(graphics, icon, 64U,
                                                          64U, &icon_texture);
    }
    const char css[] = ".theme { fill: #42d6b4 !important; }";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_set_stylesheet(icon, css, sizeof(css) - 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_update_from_svg(icon_texture,
            (sulfur_graphics_image_region){.width = 64U, .height = 64U}, icon);
    }
    sulfur_graphics_sprite_settings sprite_settings = {
        .alpha_threshold = 100U,
        .max_error = 0.5f,
        .max_vertices = 256U,
    };
    uint32_t required_vertices = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_create_from_svg(graphics,
            icon, 64U, 64U, &sprite_settings, &required_vertices, &sprite);
    }
    const float positions[] = {0.0f, 0.0f, 160.0f, 0.0f, 160.0f, 120.0f, 0.0f, 120.0f};
    const float texcoords[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    sulfur_graphics_geometry_desc quad_desc = {
        .positions = positions,
        .position_components = 2U,
        .vertex_count = 4U,
        .texcoords = texcoords,
        .indices = indices,
        .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }
    const double scales[] = {1.0, 1.5, 2.0};
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < 3U; ++i) {
        uint32_t width = (uint32_t)(160.0 * scales[i]);
        uint32_t height = (uint32_t)(120.0 * scales[i]);
        status = sulfur_graphics_texture_create_from_svg(graphics, artwork,
                                                          width, height,
                                                          &artwork_texture);
        bool frame_active = false;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_begin(target, 512U, 256U, 1U);
            frame_active = status == SULFUR_STATUS_SUCCESS;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.08f, 0.10f, 0.15f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target, 0.0f, 512.0f,
                                                       0.0f, 256.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_textured(target, quad,
                artwork_texture, NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
        }
        if (frame_active) {
            sulfur_status end = sulfur_graphics_end(target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_wait(target);
        }
        sulfur_status release = sulfur_graphics_texture_destroy(artwork_texture);
        artwork_texture = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = release;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            printf("Rendered parsed SVG at %u x %u for logical 160 x 120\n",
                   width, height);
        }
    }
    sulfur_graphics_target_destroy(target);
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (sprite != NULL) {
        sulfur_status end = sulfur_graphics_sprite_geometry_destroy(sprite);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (icon_texture != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(icon_texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_svg_destroy(artwork);
    sulfur_svg_destroy(icon);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "SVG Graphics example failed: %d\n", status);
        return 1;
    }
    return 0;
}
