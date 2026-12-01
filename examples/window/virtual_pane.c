#define _POSIX_C_SOURCE 200809L

#include "tests/integration/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static sulfur_status run_headless_virtual_pane(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *pane = NULL;
    sulfur_graphics_geometry *triangle = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 256U, 256U, &pane);
    }
    const float positions[] = {
        -0.75f, 0.65f, 0.0f, -0.75f, 0.75f, 0.65f,
    };
    const float colors[] = {
        0.95f, 0.35f, 0.25f, 1.0f,
        0.25f, 0.90f, 0.55f, 1.0f,
        0.25f, 0.55f, 0.98f, 1.0f,
    };
    const sulfur_graphics_geometry_desc desc = {
        .positions = positions,
        .position_components = 2U,
        .vertex_count = 3U,
        .colors = colors,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &desc, &triangle);
    }
    sulfur_graphics_target *target = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(pane, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.08f, 0.11f, 0.18f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, -1.0f, 1.0f, -1.0f, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(target, triangle,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_end(pane);
    }
    sulfur_graphics_texture *texture = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_texture(pane, &texture);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (texture == NULL || sulfur_pane_get_window(pane) != NULL)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (triangle != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(triangle);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_pane_destroy(pane);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("Headless virtual pane rendered 256x256 offscreen GPU texture without a window.");
    }
    return status;
}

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

int main(int argc, char **argv)
{
    const bool headless = argc == 2 && strcmp(argv[1], "--headless") == 0;
    uint32_t frames = 0U;
    if (!headless && !sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: virtual_pane [--frames N | --headless]\n", stderr);
        return 2;
    }
    if (headless) {
        const sulfur_status status = run_headless_virtual_pane();
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "Offscreen frame failed: %s\n", sulfur_status_string(status));
            return 1;
        }
        puts("Offscreen Vulkan frame completed.");
        return 0;
    }
    sulfur_window_context *context = NULL;
    sulfur_status status = sulfur_window_context_create(&context);

    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *base = NULL;
    sulfur_pane *scene_pane = NULL;
    sulfur_pane *composite_pane = NULL;
    sulfur_graphics_geometry *spinner = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur Virtual Pane";
    config.width = 960U;
    config.height = 640U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_get_default_pane(window, &base);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 256U, 256U, &scene_pane);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 256U, 256U, &composite_pane);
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
        status = sulfur_graphics_geometry_create(graphics, &spinner_desc, &spinner);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }

    sulfur_graphics_texture *scene_tex = NULL;
    sulfur_graphics_texture *composite_tex = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_texture(scene_pane, &scene_tex);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_texture(composite_pane, &composite_tex);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("GR-006 virtual_pane example: close the window to exit.");
    }

    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const struct timespec delay = {.tv_nsec = 16000000L};
    uint32_t tick = 0U;
    uint32_t presented = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) && (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
            break;
        }
        const float angle = (float)tick * 0.03f;
        sulfur_graphics_target *target = NULL;

        /* 1. Render animated geometry into offscreen scene_pane. */
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(scene_pane, &target);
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
            status = sulfur_graphics_draw(target, spinner, white);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(scene_pane);
        }

        /* 2. Composite scene_pane into a second virtual pane (virtual -> virtual). */
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(composite_pane, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.06f, 0.12f, 0.10f, 0.85f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_transformed(target, quad, scene_tex,
                SULFUR_GRAPHICS_FILTER_LINEAR, 128.0f, 128.0f, 1.05f, 1.05f,
                -angle * 0.5f, (sulfur_graphics_color){0.85f, 1.0f, 0.90f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(composite_pane);
        }

        /* 3. Display virtual pane textures multiple times in the window with varied transforms. */
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(base, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.05f, 0.07f, 0.11f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_transformed(target, quad, scene_tex,
                SULFUR_GRAPHICS_FILTER_NEAREST, 200.0f, 200.0f, 1.0f, 1.0f, 0.0f, white);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_transformed(target, quad, scene_tex,
                SULFUR_GRAPHICS_FILTER_LINEAR, 480.0f, 220.0f, 1.25f, 0.85f,
                0.35f * sinf(angle), (sulfur_graphics_color){1.0f, 0.92f, 0.85f, 0.95f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_transformed(target, quad, composite_tex,
                SULFUR_GRAPHICS_FILTER_LINEAR, 760.0f, 240.0f, 1.1f, 1.1f,
                0.2f, white);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_transformed(target, quad, scene_tex,
                SULFUR_GRAPHICS_FILTER_LINEAR, 340.0f, 470.0f, 1.6f, 0.7f,
                -0.15f, (sulfur_graphics_color){0.75f, 0.90f, 1.0f, 0.80f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_transformed(target, quad, composite_tex,
                SULFUR_GRAPHICS_FILTER_NEAREST, 660.0f, 470.0f, 0.9f, 0.9f,
                angle * 0.25f, white);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(base);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
            presented += status == SULFUR_STATUS_SUCCESS;
        }
        ++tick;
        (void)nanosleep(&delay, NULL);
    }

    sulfur_window_destroy(window);
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (spinner != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(spinner);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_pane_destroy(composite_pane);
    sulfur_pane_destroy(scene_pane);
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Virtual pane example failed: %s\n",
                sulfur_status_string(status));
        return 1;
    }
    return 0;
}
