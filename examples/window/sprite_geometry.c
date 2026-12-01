#define _POSIX_C_SOURCE 200809L

#include "tests/integration/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static uint8_t coverage(float signed_distance)
{
    float alpha = 128.0f + signed_distance * 160.0f;
    return (uint8_t)fmaxf(0.0f, fminf(255.0f, alpha));
}

static void make_star(uint8_t pixels[64U * 64U * 4U])
{
    for (uint32_t y = 0U; y < 64U; ++y) {
        for (uint32_t x = 0U; x < 64U; ++x) {
            float dx = (float)x + 0.5f - 32.0f;
            float dy = (float)y + 0.5f - 32.0f;
            float angle = atan2f(dy, dx);
            float distance = hypotf(dx, dy);
            float radius = 21.0f + 9.0f * cosf(5.0f * angle);
            size_t offset = ((size_t)y * 64U + x) * 4U;
            pixels[offset] = 255U;
            pixels[offset + 1U] = (uint8_t)(115U + x);
            pixels[offset + 2U] = 65U;
            pixels[offset + 3U] = coverage(radius - distance);
        }
    }
}

static void make_complex(uint8_t pixels[96U * 96U * 4U])
{
    for (uint32_t y = 0U; y < 96U; ++y) {
        for (uint32_t x = 0U; x < 96U; ++x) {
            float dx = (float)x + 0.5f - 42.0f;
            float dy = (float)y + 0.5f - 52.0f;
            float angle = atan2f(dy, dx);
            float distance = hypotf(dx, dy);
            float outer = 29.0f + 5.0f * sinf(7.0f * angle) +
                          2.0f * cosf(11.0f * angle);
            float inner = 10.0f + 2.0f * cosf(5.0f * angle);
            float body = fminf(outer - distance, distance - inner);
            float island = 8.0f - hypotf((float)x + 0.5f - 82.0f,
                                         (float)y + 0.5f - 15.0f);
            size_t offset = ((size_t)y * 96U + x) * 4U;
            pixels[offset] = (uint8_t)(50U + x);
            pixels[offset + 1U] = (uint8_t)(130U + y);
            pixels[offset + 2U] = 235U;
            pixels[offset + 3U] = coverage(fmaxf(body, island));
        }
    }
}

static double elapsed_ms(struct timespec start, struct timespec end)
{
    return (double)(end.tv_sec - start.tv_sec) * 1000.0 +
           (double)(end.tv_nsec - start.tv_nsec) / 1000000.0;
}

static sulfur_status draw_panel(sulfur_graphics_target *target,
                                sulfur_graphics_geometry *rectangle,
                                sulfur_graphics_texture *texture,
                                sulfur_graphics_sprite_geometry *sprite,
                                uint32_t image_size, uint32_t column,
                                uint32_t row)
{
    float panel_x = 24.0f + 310.0f * column;
    float panel_y = 35.0f + 360.0f * row;
    float scale = image_size == 64U ? 3.6f : 2.4f;
    float origin_x = panel_x + 28.0f;
    float origin_y = panel_y + 63.0f;
    sulfur_status status = sulfur_graphics_fill_rounded_rect(target,
        panel_x, panel_y, 288.0f, 328.0f, 14.0f,
        (sulfur_graphics_color){0.13f, 0.17f, 0.24f, 1.0f});
    const char *labels[] = {"Rectangle", "Low fidelity", "Medium fidelity",
                            "High fidelity"};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, labels[column],
            panel_x + 18.0f, panel_y + 31.0f, 18.0f, 250.0f,
            (sulfur_graphics_color){0.95f, 0.96f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f translation = sulfur_transform_translation_f32(
            (sulfur_vec3f){origin_x, origin_y, 0.0f});
        sulfur_mat4f sizing = sulfur_transform_scale_f32(
            (sulfur_vec3f){scale, scale, 1.0f});
        status = sulfur_graphics_set_mapping(target,
            sulfur_transform_compose_f32(translation, sizing));
    }
    sulfur_graphics_geometry *drawable = rectangle;
    if (status == SULFUR_STATUS_SUCCESS && sprite != NULL) {
        status = sulfur_graphics_sprite_geometry_get_geometry(sprite, &drawable);
    }
    if (status == SULFUR_STATUS_SUCCESS && drawable != NULL) {
        status = sulfur_graphics_draw_textured(target, drawable, texture, NULL,
            SULFUR_GRAPHICS_FILTER_LINEAR,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status != SULFUR_STATUS_SUCCESS || sprite == NULL) {
        return status;
    }
    sulfur_graphics_sprite_mesh_view view = {0};
    status = sulfur_graphics_sprite_geometry_get_mesh(sprite, &view);
    for (uint32_t i = 0U; i < view.index_count && status == SULFUR_STATUS_SUCCESS;
         i += 3U) {
        for (uint32_t edge = 0U; edge < 3U && status == SULFUR_STATUS_SUCCESS;
             ++edge) {
            uint32_t a = view.indices[i + edge];
            uint32_t b = view.indices[i + (edge + 1U) % 3U];
            status = sulfur_graphics_stroke_line(target,
                origin_x + scale * view.positions[(size_t)a * 2U],
                origin_y + scale * view.positions[(size_t)a * 2U + 1U],
                origin_x + scale * view.positions[(size_t)b * 2U],
                origin_y + scale * view.positions[(size_t)b * 2U + 1U],
                1.0f, (sulfur_graphics_color){0.07f, 0.10f, 0.15f, 0.72f});
        }
    }
    for (uint32_t i = 0U; i < view.vertex_count && status == SULFUR_STATUS_SUCCESS;
         ++i) {
        status = sulfur_graphics_fill_rounded_rect(target,
            origin_x + scale * view.positions[(size_t)i * 2U] - 2.0f,
            origin_y + scale * view.positions[(size_t)i * 2U + 1U] - 2.0f,
            4.0f, 4.0f, 2.0f,
            (sulfur_graphics_color){1.0f, 0.9f, 0.2f, 0.95f});
    }
    return status;
}

int main(int argc, char **argv)
{
    const bool headless = argc == 2 && strcmp(argv[1], "--headless") == 0;
    uint32_t frames = 0U;
    if (!headless && !sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: sprite_geometry [--frames N | --headless]\n", stderr);
        return 2;
    }
    uint8_t star_pixels[64U * 64U * 4U];
    uint8_t complex_pixels[96U * 96U * 4U];
    make_star(star_pixels);
    make_complex(complex_pixels);
    const uint8_t *images[] = {star_pixels, complex_pixels};
    const uint32_t sizes[] = {64U, 96U};
    const float errors[] = {5.0f, 2.0f, 0.5f};
    sulfur_window_context *window_context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *offscreen = NULL;
    sulfur_graphics_sprite_geometry *sprites[2][3] = {{0}};
    sulfur_graphics_texture *textures[2] = {0};
    sulfur_graphics_geometry *rectangles[2] = {0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (headless) {
        status = sulfur_graphics_context_create(&graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_offscreen_target_create(graphics, 1U, 1U,
                                                              &offscreen);
        }
    } else {
        status = sulfur_window_context_create(&window_context);
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur Sprite Geometry";
        config.width = 1280U;
        config.height = 760U;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_create(window_context, &config, &window);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_context_get_graphics(window_context, &graphics);
        }
    }
    for (uint32_t row = 0U; row < 2U && status == SULFUR_STATUS_SUCCESS; ++row) {
        for (uint32_t level = 0U; level < 3U && status == SULFUR_STATUS_SUCCESS;
             ++level) {
            sulfur_graphics_sprite_settings settings = {
                .alpha_threshold = 96U,
                .max_error = errors[level],
                .max_vertices = 2048U,
                .edge_padding = 1.0f,
            };
            struct timespec start = {0};
            struct timespec end = {0};
            (void)clock_gettime(CLOCK_MONOTONIC, &start);
            uint32_t required = 0U;
            status = sulfur_graphics_sprite_geometry_create(graphics,
                sizes[row], sizes[row], images[row], &settings, &required,
                &sprites[row][level]);
            (void)clock_gettime(CLOCK_MONOTONIC, &end);
            if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_graphics_sprite_mesh_view view = {0};
                status = sulfur_graphics_sprite_geometry_get_mesh(
                    sprites[row][level], &view);
                if (status == SULFUR_STATUS_SUCCESS) {
                    printf("%s error=%.1f vertices=%u triangles=%u generation_ms=%.3f\n",
                        row == 0U ? "star" : "complex", errors[level],
                        view.vertex_count, view.index_count / 3U,
                        elapsed_ms(start, end));
                }
            } else {
                fprintf(stderr, "%s error=%.1f required_vertices=%u\n",
                    row == 0U ? "star" : "complex", errors[level], required);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        uint32_t required = 0U;
        bool regenerated = true;
        sulfur_graphics_sprite_settings settings = {
            .alpha_threshold = 96U, .max_error = errors[0],
            .max_vertices = 2048U, .edge_padding = 1.0f,
        };
        status = sulfur_graphics_sprite_geometry_update(sprites[0][0],
            sizes[0], sizes[0], images[0], &settings, &required, &regenerated);
        if (status == SULFUR_STATUS_SUCCESS) {
            printf("unchanged sprite regenerated=%s\n", regenerated ? "yes" : "no");
        }
    }
    if (!headless) {
        for (uint32_t row = 0U; row < 2U && status == SULFUR_STATUS_SUCCESS; ++row) {
            status = sulfur_graphics_texture_create(graphics, sizes[row],
                sizes[row], images[row], &textures[row]);
            const float positions[] = {0.0f, 0.0f, (float)sizes[row], 0.0f,
                (float)sizes[row], (float)sizes[row], 0.0f, (float)sizes[row]};
            const float uv[] = {0.0f, 0.0f, 1.0f, 0.0f,
                                1.0f, 1.0f, 0.0f, 1.0f};
            const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
            const sulfur_graphics_geometry_desc desc = {
                .positions = positions, .position_components = 2U,
                .vertex_count = 4U, .texcoords = uv,
                .indices = indices, .index_count = 6U,
                .topology = SULFUR_GRAPHICS_TRIANGLES,
            };
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_geometry_create(graphics, &desc,
                                                          &rectangles[row]);
            }
        }
    }
    sulfur_pane *pane = NULL;
    if (!headless && status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_get_default_pane(window, &pane);
    }
    const struct timespec delay = {.tv_nsec = 16000000L};
    uint32_t presented = 0U;
    sulfur_window_info previous = {0};
    while (!headless && status == SULFUR_STATUS_SUCCESS &&
           !sulfur_window_should_close(window) && (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(window_context);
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
            status = sulfur_window_wait_events(window_context);
            continue;
        }
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_pane_frame_reuse(pane);
            if (status == SULFUR_STATUS_RESOURCE_BUSY) {
                status = sulfur_pane_frame_begin(pane, &target);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_graphics_clear(target,
                        (sulfur_graphics_color){0.07f, 0.09f, 0.14f, 1.0f});
                }
                for (uint32_t row = 0U; row < 2U && status == SULFUR_STATUS_SUCCESS;
                     ++row) {
                    for (uint32_t column = 0U; column < 4U &&
                         status == SULFUR_STATUS_SUCCESS; ++column) {
                        status = draw_panel(target, rectangles[row], textures[row],
                            column == 0U ? NULL : sprites[row][column - 1U],
                            sizes[row], column, row);
                    }
                }
                sulfur_status ended = sulfur_pane_frame_end(pane);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = ended;
                }
            }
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
    for (uint32_t row = 0U; row < 2U; ++row) {
        for (uint32_t level = 0U; level < 3U; ++level) {
            if (sprites[row][level] != NULL) {
                sulfur_status destroyed = sulfur_graphics_sprite_geometry_destroy(
                    sprites[row][level]);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = destroyed;
                }
            }
        }
        if (rectangles[row] != NULL) {
            sulfur_status destroyed = sulfur_graphics_geometry_destroy(rectangles[row]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = destroyed;
            }
        }
        if (textures[row] != NULL) {
            sulfur_status destroyed = sulfur_graphics_texture_destroy(textures[row]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = destroyed;
            }
        }
    }
    sulfur_graphics_target_destroy(offscreen);
    if (headless && graphics != NULL) {
        sulfur_status destroyed = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    sulfur_window_context_destroy(window_context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Sprite geometry example failed: %s\n",
                sulfur_status_string(status));
        return 1;
    }
    return 0;
}
