#define _POSIX_C_SOURCE 200809L

#include "tests/integration/visual_example.h"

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
    return sulfur_mat4f_mul(back, sulfur_mat4f_mul(rotation, to_origin));
}

int main(int argc, char **argv)
{
    uint32_t frames = 0U;
    const char *font_path = NULL;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc &&
            sulfur_example_parse_frames(argv[i + 1], &frames)) {
            ++i;
        } else if (argv[i][0] != '-' && font_path == NULL) {
            font_path = argv[i];
        } else {
            fputs("Usage: text [FONT] [--frames N]\n", stderr);
            return 2;
        }
    }
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_font *owned_font = NULL;
    sulfur_graphics_font *font = NULL;
    sulfur_graphics_geometry *backdrop_quad = NULL;
    sulfur_graphics_texture *backdrop_texture = NULL;
    sulfur_pane *back_pane = NULL;
    sulfur_pane *front_pane = NULL;

    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur General Text";
    config.width = 960U;
    config.height = 640U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (font_path != NULL) {
            status = load_font_file(graphics, font_path, &owned_font);
            font = owned_font;
        } else {
            status = sulfur_graphics_get_default_font(graphics, &font);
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
                                                &backdrop_texture);
    }
    const float quad_positions[] = {
        36.0f, 32.0f, 924.0f, 32.0f, 924.0f, 250.0f, 36.0f, 250.0f,
    };
    const float quad_uvs[] = {
        0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f,
    };
    const uint32_t quad_indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_desc quad_desc = {
        .positions = quad_positions,
        .position_components = 2U,
        .vertex_count = 4U,
        .texcoords = quad_uvs,
        .indices = quad_indices,
        .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &backdrop_quad);
    }

    const sulfur_pane_config back_config = {
        .bounds = {.x = 48, .y = 280, .width = 500U, .height = 310U},
        .stacking_order = 1,
        .visible = true,
    };
    const sulfur_pane_config front_config = {
        .bounds = {.x = 420, .y = 330, .width = 490U, .height = 270U},
        .stacking_order = 2,
        .visible = true,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &back_config, &back_pane);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &front_config, &front_pane);
    }

    sulfur_graphics_font_metrics title_metrics = {0};
    float title_width = 0.0f;
    const char *headline = "Sulfur Text — Café • π ≈ 3.14";
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_font_get_metrics(font, 36.0f, &title_metrics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_font_measure(font, headline, 36.0f, &title_width);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("Rendered headline width: %.2f px (line height %.2f px). Close window to exit.\n",
               title_width, title_metrics.line_height);
    }

    const struct timespec delay = {.tv_nsec = 16000000L};
    float angle = 0.0f;
    uint32_t presented = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) && (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window)) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.06f, 0.08f, 0.12f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_draw_textured(target, backdrop_quad,
                backdrop_texture, NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_fill_rect(target, 64.0f, 108.0f,
                title_width, 3.0f,
                (sulfur_graphics_color){0.98f, 0.78f, 0.30f, 0.85f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_draw_font_text(target, font, headline,
                64.0f, 100.0f, 36.0f, 0.0f, SULFUR_GRAPHICS_TEXT_LEFT,
                (sulfur_graphics_color){0.98f, 0.99f, 1.0f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_draw_font_text(target, font,
                "Centered text over textured geometry (50% opacity)",
                36.0f, 165.0f, 20.0f, 888.0f, SULFUR_GRAPHICS_TEXT_CENTER,
                (sulfur_graphics_color){0.95f, 0.90f, 0.65f, 0.55f});
        }
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_graphics_draw_font_text(target, font,
                "Right-aligned caption at 15px",
                36.0f, 215.0f, 15.0f, 864.0f, SULFUR_GRAPHICS_TEXT_RIGHT,
                (sulfur_graphics_color){0.72f, 0.92f, 1.0f, 0.92f});
        }

        sulfur_graphics_target *pane_target = NULL;
        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_pane_frame_begin(back_pane, &pane_target);
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_graphics_clear(pane_target,
                (sulfur_graphics_color){0.11f, 0.14f, 0.21f, 0.95f});
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_graphics_stroke_rect(pane_target, 1.0f, 1.0f,
                498.0f, 308.0f, 2.0f,
                (sulfur_graphics_color){0.35f, 0.65f, 0.95f, 0.85f});
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_graphics_draw_font_text(pane_target, font,
                "Back Pane: Sizes & Alignment", 20.0f, 44.0f, 24.0f, 0.0f,
                SULFUR_GRAPHICS_TEXT_LEFT,
                (sulfur_graphics_color){0.55f, 0.85f, 1.0f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_graphics_draw_font_text(pane_target, font,
                "Small 13px crisp Vulkan glyph coverage", 20.0f, 84.0f, 13.0f, 0.0f,
                SULFUR_GRAPHICS_TEXT_LEFT,
                (sulfur_graphics_color){0.86f, 0.90f, 0.96f, 0.95f});
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_graphics_draw_font_text(pane_target, font,
                "Truncated text with max width ellipsis demonstration",
                20.0f, 126.0f, 18.0f, 260.0f, SULFUR_GRAPHICS_TEXT_LEFT,
                (sulfur_graphics_color){0.98f, 0.62f, 0.45f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_graphics_set_mapping(pane_target,
                rotate_around(185.0f, 225.0f, -0.22f));
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_graphics_draw_font_text(pane_target, font,
                "Rotated Static Label", 185.0f, 225.0f, 22.0f, 0.0f,
                SULFUR_GRAPHICS_TEXT_CENTER,
                (sulfur_graphics_color){0.52f, 0.95f, 0.65f, 0.95f});
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_pane_frame_end(back_pane);
        }

        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_pane_frame_begin(front_pane, &pane_target);
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_graphics_clear(pane_target,
                (sulfur_graphics_color){0.17f, 0.12f, 0.22f, 0.92f});
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_graphics_stroke_rect(pane_target, 1.0f, 1.0f,
                488.0f, 268.0f, 2.0f,
                (sulfur_graphics_color){0.92f, 0.52f, 0.85f, 0.90f});
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_graphics_draw_font_text(pane_target, font,
                "Overlapping Front Pane", 24.0f, 42.0f, 24.0f, 442.0f,
                SULFUR_GRAPHICS_TEXT_CENTER,
                (sulfur_graphics_color){1.0f, 0.82f, 0.96f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_graphics_set_mapping(pane_target,
                rotate_around(245.0f, 155.0f, sinf(angle) * 0.45f));
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_graphics_draw_font_text(pane_target, font,
                "Animated Rotation & Caching", 245.0f, 155.0f, 26.0f, 0.0f,
                SULFUR_GRAPHICS_TEXT_CENTER,
                (sulfur_graphics_color){1.0f, 0.85f, 0.35f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && pane_target != NULL) {
            status = sulfur_pane_frame_end(front_pane);
        }

        if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
            status = sulfur_window_frame_end(window);
            presented += status == SULFUR_STATUS_SUCCESS;
        }
        angle += 0.025f;
        (void)nanosleep(&delay, NULL);
    }

    sulfur_pane_destroy(front_pane);
    sulfur_pane_destroy(back_pane);
    sulfur_window_destroy(window);
    if (owned_font != NULL) {
        sulfur_status destroyed = sulfur_graphics_font_destroy(owned_font);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    if (backdrop_quad != NULL) {
        sulfur_status destroyed = sulfur_graphics_geometry_destroy(backdrop_quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    if (backdrop_texture != NULL) {
        sulfur_status destroyed = sulfur_graphics_texture_destroy(backdrop_texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Text example failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
