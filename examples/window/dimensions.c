#define _POSIX_C_SOURCE 200809L

#include "tests/integration/visual_example.h"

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

int main(int argc, char **argv)
{
    const bool headless = argc == 2 && strcmp(argv[1], "--headless") == 0;
    uint32_t frames = 0U;
    if (!headless && !sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: dimensions [--frames N | --headless]\n", stderr);
        return 2;
    }
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_geometry *mesh = NULL;
    sulfur_graphics_geometry *sprite = NULL;
    sulfur_graphics_geometry *screen = NULL;
    sulfur_graphics_texture *image = NULL;
    sulfur_pane *virtual = NULL;
    sulfur_pane *base = NULL;
    sulfur_pane *panes[5] = {0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (!headless) {
        status = sulfur_window_context_create(&context);
    }
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur Dimensions";
        config.width = 1260U;
        config.height = 820U;
        config.resizable = false;
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS && headless) {
        status = sulfur_graphics_context_create(&graphics);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 590U, 330U, &virtual);
    }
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
    const sulfur_graphics_geometry_desc mesh_desc = {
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
    const sulfur_graphics_geometry_desc sprite_desc = {
        .positions = &sprite_positions[0][0], .position_components = 3U,
        .vertex_count = 4U, .texcoords = &sprite_uv[0][0],
        .indices = quad_indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const float screen_positions[4][2] = {
        {0.0f, 0.0f}, {590.0f, 0.0f},
        {590.0f, 330.0f}, {0.0f, 330.0f},
    };
    const sulfur_graphics_geometry_desc screen_desc = {
        .positions = &screen_positions[0][0], .position_components = 2U,
        .vertex_count = 4U, .texcoords = &sprite_uv[0][0],
        .indices = quad_indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &mesh_desc, &mesh);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &sprite_desc, &sprite);
    }
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        status = sulfur_graphics_geometry_create(graphics, &screen_desc, &screen);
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
        status = sulfur_graphics_texture_create(graphics, 64U, 64U, pixels, &image);
    }
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        status = sulfur_window_get_default_pane(window, &base);
    }
    const sulfur_pane_config configs[5] = {
        {.bounds = {20, 60, 390U, 330U}, .stacking_order = 1, .visible = true},
        {.bounds = {435, 60, 390U, 330U}, .stacking_order = 2, .visible = true},
        {.bounds = {850, 60, 390U, 330U}, .stacking_order = 3,
         .visible = true, .buffered = true},
        {.bounds = {20, 430, 590U, 330U}, .stacking_order = 4, .visible = true},
        {.bounds = {650, 430, 590U, 330U}, .stacking_order = 5, .visible = true},
    };
    for (size_t i = 0U; i < 5U && status == SULFUR_STATUS_SUCCESS &&
         !headless; ++i) {
        status = sulfur_pane_create(window, &configs[i], &panes[i]);
    }
    sulfur_graphics_texture *virtual_image = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_texture(virtual, &virtual_image);
    }
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const struct timespec delay = {.tv_nsec = 16000000L};
    float phase = 0.0f;
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        puts("Dimensions example: five pane approaches. Close the window to exit.");
    }
    uint32_t presented = 0U;
    while (status == SULFUR_STATUS_SUCCESS &&
           (headless || !sulfur_window_should_close(window)) && (frames == 0U || presented < frames)) {
        if (!headless) {
            status = sulfur_window_poll_events(context);
            if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
                break;
            }
        }
        status = render_scene(virtual, mesh, sprite, image, 3U, phase);
        if (status != SULFUR_STATUS_SUCCESS || headless) {
            break;
        }
        sulfur_graphics_target *target = NULL;
        status = sulfur_window_frame_begin(window, &target);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(base, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.05f, 0.07f, 0.11f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(base);
        }
        for (uint32_t i = 0U; i < 5U && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (i == 3U) {
                status = sulfur_pane_frame_begin(panes[i], &target);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_graphics_draw_textured(target, screen,
                        virtual_image, NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white);
                    sulfur_status end = sulfur_pane_frame_end(panes[i]);
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = end;
                    }
                }
            } else {
                status = render_scene(panes[i], mesh, sprite, image, i, phase);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
            presented += status == SULFUR_STATUS_SUCCESS;
        }
        phase += 0.016f;
        (void)nanosleep(&delay, NULL);
    }
    sulfur_window_destroy(window);
    sulfur_pane_destroy(virtual);
    if (screen != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(screen);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (sprite != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(sprite);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (mesh != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (image != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(image);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (headless && graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Dimensions example failed: %s\n",
                sulfur_status_string(status));
        return 1;
    }
    if (headless) {
        puts("Dimensions virtual pane rendered mixed planar and spatial content without a window.");
    }
    return 0;
}
