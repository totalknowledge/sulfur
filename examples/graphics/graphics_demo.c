#define _POSIX_C_SOURCE 200809L

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <errno.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct demo_assets {
    sulfur_graphics_geometry *cube;
    sulfur_graphics_geometry *tile;
    sulfur_graphics_geometry *screen;
    sulfur_graphics_sprite_geometry *sprite;
    sulfur_graphics_geometry *sprite_mesh;
    sulfur_graphics_texture *sprite_image;
    sulfur_graphics_texture *virtual_image;
} demo_assets;

typedef struct demo_options {
    float retention;
    uint32_t frames;
    bool headless;
} demo_options;

static const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};

static bool parse_options(int argc, char **argv, demo_options *options)
{
    *options = (demo_options){.retention = 0.5f};
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            options->headless = true;
        } else if (strcmp(argv[i], "--retention") == 0 && i + 1 < argc) {
            char *end = NULL;
            options->retention = strtof(argv[++i], &end);
            if (end == argv[i] || *end != '\0' || !isfinite(options->retention) ||
                options->retention < 0.0f || options->retention > 1.0f) {
                return false;
            }
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            char *end = NULL;
            errno = 0;
            unsigned long count = strtoul(argv[++i], &end, 10);
            if (errno != 0 || *end != '\0' || count == 0UL ||
                count > UINT32_MAX || argv[i][0] == '-') {
                return false;
            }
            options->frames = (uint32_t)count;
        } else {
            return false;
        }
    }
    if (options->headless && options->frames == 0U) {
        options->frames = 3U;
    }
    return true;
}

static sulfur_status create_assets(sulfur_graphics_context *graphics,
                                    demo_assets *assets)
{
    const float cube_positions[8][3] = {
        {-1.0f, -1.0f, -1.0f}, {1.0f, -1.0f, -1.0f},
        {1.0f, 1.0f, -1.0f}, {-1.0f, 1.0f, -1.0f},
        {-1.0f, -1.0f, 1.0f}, {1.0f, -1.0f, 1.0f},
        {1.0f, 1.0f, 1.0f}, {-1.0f, 1.0f, 1.0f},
    };
    const float cube_colors[8][4] = {
        {0.98f, 0.45f, 0.32f, 1.0f}, {1.0f, 0.80f, 0.34f, 1.0f},
        {0.39f, 0.93f, 0.62f, 1.0f}, {0.38f, 0.72f, 1.0f, 1.0f},
        {0.76f, 0.52f, 1.0f, 1.0f}, {1.0f, 0.59f, 0.74f, 1.0f},
        {0.37f, 0.88f, 0.94f, 1.0f}, {0.93f, 0.89f, 0.50f, 1.0f},
    };
    const uint32_t cube_indices[36] = {
        0U, 2U, 1U, 0U, 3U, 2U, 4U, 5U, 6U, 4U, 6U, 7U,
        0U, 1U, 5U, 0U, 5U, 4U, 3U, 7U, 6U, 3U, 6U, 2U,
        1U, 2U, 6U, 1U, 6U, 5U, 0U, 4U, 7U, 0U, 7U, 3U,
    };
    const sulfur_graphics_geometry_desc cube_desc = {
        .positions = &cube_positions[0][0], .position_components = 3U,
        .vertex_count = 8U, .colors = &cube_colors[0][0],
        .indices = cube_indices, .index_count = 36U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    sulfur_status status = sulfur_graphics_geometry_create(graphics, &cube_desc,
                                                            &assets->cube);
    const float tile_positions[4][2] = {
        {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f},
    };
    const float screen_positions[4][2] = {
        {0.0f, 0.0f}, {320.0f, 0.0f}, {320.0f, 180.0f}, {0.0f, 180.0f},
    };
    const float uv[4][2] = {
        {0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f},
    };
    const uint32_t quad_indices[6] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_desc tile_desc = {
        .positions = &tile_positions[0][0], .position_components = 2U,
        .vertex_count = 4U, .indices = quad_indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const sulfur_graphics_geometry_desc screen_desc = {
        .positions = &screen_positions[0][0], .position_components = 2U,
        .vertex_count = 4U, .texcoords = &uv[0][0],
        .indices = quad_indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &tile_desc,
                                                 &assets->tile);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &screen_desc,
                                                 &assets->screen);
    }
    uint8_t pixels[64U * 64U * 4U];
    for (uint32_t y = 0U; y < 64U; ++y) {
        for (uint32_t x = 0U; x < 64U; ++x) {
            float dx = (float)x - 31.5f;
            float dy = (float)y - 31.5f;
            float angle = atan2f(dy, dx);
            float radius = 21.0f + 8.0f * cosf(5.0f * angle);
            float alpha = fmaxf(0.0f, fminf(255.0f,
                128.0f + (radius - hypotf(dx, dy)) * 160.0f));
            size_t offset = ((size_t)y * 64U + x) * 4U;
            pixels[offset] = 255U;
            pixels[offset + 1U] = (uint8_t)(126U + x);
            pixels[offset + 2U] = 70U;
            pixels[offset + 3U] = (uint8_t)alpha;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 64U, 64U,
                                                pixels, &assets->sprite_image);
    }
    const sulfur_graphics_sprite_settings settings = {
        .alpha_threshold = 96U, .max_error = 2.0f,
        .max_vertices = 1024U, .edge_padding = 1.0f,
    };
    uint32_t required = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_create(graphics, 64U, 64U,
            pixels, &settings, &required, &assets->sprite);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_get_geometry(assets->sprite,
                                                               &assets->sprite_mesh);
    }
    return status;
}

static sulfur_status destroy_assets(demo_assets *assets)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (assets->sprite != NULL) {
        status = sulfur_graphics_sprite_geometry_destroy(assets->sprite);
    }
    if (assets->screen != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(assets->screen);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (assets->tile != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(assets->tile);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (assets->cube != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(assets->cube);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (assets->sprite_image != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(assets->sprite_image);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static sulfur_mat4f cube_model(sulfur_vec3f position, float angle, float scale)
{
    return sulfur_transform_compose_f32(
        sulfur_transform_translation_f32(position),
        sulfur_transform_compose_f32(
            sulfur_transform_rotate_y_f32(angle),
            sulfur_transform_compose_f32(
                sulfur_transform_rotate_x_f32(angle * 0.48f),
                sulfur_transform_scale_uniform_f32(scale))));
}

static sulfur_status draw_spatial(sulfur_graphics_target *target,
                                   const demo_assets *assets, float phase,
                                   float aspect)
{
    sulfur_status status = sulfur_graphics_clear(target,
        (sulfur_graphics_color){0.07f, 0.10f, 0.18f, 1.0f});
    sulfur_mat4f projection = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_perspective_f32(1.0f, aspect, 0.1f,
                                                  40.0f, &projection);
    }
    sulfur_mat4f view = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){0.0f, 0.0f, -7.0f}),
        sulfur_transform_rotate_y_f32(0.30f * sinf(phase * 0.6f)));
    const sulfur_graphics_depth_state opaque = {
        .test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK,
        .clockwise_front = true,
    };
    for (uint32_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
        float x = ((float)i - 1.0f) * 1.65f;
        sulfur_mat4f model = cube_model((sulfur_vec3f){x, 0.0f,
            i == 1U ? -0.7f : 0.4f}, phase * (0.6f + 0.2f * i), 0.85f);
        status = sulfur_graphics_draw_spatial(target, assets->cube, white,
                                               model, view, projection, opaque);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f billboard = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){-2.1f, 1.1f, 1.5f}),
            sulfur_transform_scale_uniform_f32(0.022f));
        status = sulfur_graphics_draw_spatial_textured(target,
            assets->sprite_mesh, assets->sprite_image, NULL,
            SULFUR_GRAPHICS_FILTER_LINEAR, white, billboard, view, projection,
            (sulfur_graphics_depth_state){.test = true, .write = false});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rounded_rect(target, 12.0f, 12.0f,
            245.0f, 38.0f, 9.0f,
            (sulfur_graphics_color){0.03f, 0.06f, 0.11f, 0.86f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "SPATIAL / DEPTH",
            24.0f, 38.0f, 18.0f, 225.0f, white);
    }
    return status;
}

static sulfur_status draw_map(sulfur_graphics_target *target,
                               const demo_assets *assets, float phase)
{
    sulfur_status status = sulfur_graphics_clear(target,
        (sulfur_graphics_color){0.08f, 0.14f, 0.17f, 1.0f});
    float scroll = fmodf(phase * 0.4f, 1.0f);
    for (uint32_t row = 0U; row < 6U && status == SULFUR_STATUS_SUCCESS; ++row) {
        for (uint32_t column = 0U; column < 11U &&
             status == SULFUR_STATUS_SUCCESS; ++column) {
            status = sulfur_graphics_set_orthographic(target, 0.0f, 10.0f,
                                                       0.0f, 6.0f);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_apply_transform(target,
                    sulfur_transform_translation_f32((sulfur_vec3f){
                        (float)column - scroll, (float)row, 0.0f}));
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                sulfur_graphics_color color = (row + column) % 3U == 0U
                    ? (sulfur_graphics_color){0.21f, 0.38f, 0.38f, 1.0f}
                    : (sulfur_graphics_color){0.13f, 0.28f, 0.31f, 1.0f};
                status = sulfur_graphics_draw(target, assets->tile, color);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.0f, 10.0f,
                                                   0.0f, 6.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_apply_transform(target,
            sulfur_transform_compose_f32(
                sulfur_transform_translation_f32((sulfur_vec3f){
                    4.2f + 0.5f * sinf(phase), 2.0f, 0.0f}),
                sulfur_transform_scale_uniform_f32(0.026f)));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, assets->sprite_mesh,
            assets->sprite_image, NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 0.0f, 0.0f, 260.0f,
            42.0f, (sulfur_graphics_color){0.03f, 0.07f, 0.10f, 0.89f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "SCROLLING PLANAR MAP",
            15.0f, 29.0f, 17.0f, 245.0f, white);
    }
    return status;
}

static sulfur_status draw_isometric(sulfur_graphics_target *target,
                                     const demo_assets *assets)
{
    sulfur_status status = sulfur_graphics_clear(target,
        (sulfur_graphics_color){0.11f, 0.13f, 0.22f, 1.0f});
    sulfur_mat4f projection = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_orthographic_f32(-4.0f, 4.0f,
            -3.1f, 3.1f, 0.1f, 30.0f, &projection);
    }
    sulfur_mat4f view = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){0.0f, 0.0f, -10.0f}),
        sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(0.60f),
                                     sulfur_transform_rotate_y_f32(-0.75f)));
    const sulfur_graphics_depth_state depth = {
        .test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK,
        .clockwise_front = true,
    };
    for (uint32_t row = 0U; row < 3U && status == SULFUR_STATUS_SUCCESS; ++row) {
        for (uint32_t column = 0U; column < 4U &&
             status == SULFUR_STATUS_SUCCESS; ++column) {
            sulfur_mat4f model = cube_model((sulfur_vec3f){
                ((float)column - 1.5f) * 1.55f,
                (row + column) % 3U == 0U ? 0.35f : -0.12f,
                ((float)row - 1.0f) * 1.55f}, 0.0f, 0.60f);
            status = sulfur_graphics_draw_spatial(target, assets->cube,
                                                  white, model, view, projection,
                                                  depth);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 0.0f, 0.0f, 270.0f,
            42.0f, (sulfur_graphics_color){0.04f, 0.06f, 0.12f, 0.90f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "ISOMETRIC / ORTHOGRAPHIC",
            16.0f, 29.0f, 17.0f, 250.0f, white);
    }
    return status;
}

static sulfur_status draw_virtual(sulfur_graphics_target *target,
                                   const demo_assets *assets, float phase)
{
    sulfur_status status = sulfur_graphics_clear(target,
        (sulfur_graphics_color){0.15f, 0.10f, 0.20f, 1.0f});
    for (uint32_t i = 0U; i < 8U && status == SULFUR_STATUS_SUCCESS; ++i) {
        float x = 25.0f + 38.0f * i;
        float y = 65.0f + 30.0f * sinf(phase + (float)i * 0.6f);
        status = sulfur_graphics_fill_rounded_rect(target, x, y, 22.0f,
            22.0f, 11.0f,
            (sulfur_graphics_color){0.52f, 0.72f, 1.0f, 0.72f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "OFFSCREEN GPU TEXTURE",
            18.0f, 34.0f, 17.0f, 284.0f, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_mapping(target,
            sulfur_transform_compose_f32(
                sulfur_transform_translation_f32((sulfur_vec3f){
                    125.0f, 90.0f, 0.0f}),
                sulfur_transform_scale_uniform_f32(1.15f)));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, assets->sprite_mesh,
            assets->sprite_image, NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white);
    }
    return status;
}

static sulfur_status draw_static(sulfur_graphics_target *target)
{
    sulfur_status status = sulfur_graphics_clear(target,
        (sulfur_graphics_color){0.10f, 0.13f, 0.20f, 0.96f});
    for (uint32_t i = 0U; i < 6U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_graphics_fill_rounded_rect(target,
            22.0f + 46.0f * i, 68.0f, 30.0f, 84.0f, 9.0f,
            (sulfur_graphics_color){0.28f, 0.43f + 0.05f * i,
                                    0.73f, 0.90f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "INDEPENDENT BUFFER",
            20.0f, 32.0f, 18.0f, 280.0f, white);
    }
    return status;
}

static sulfur_status draw_virtual_view(sulfur_graphics_target *target,
                                        const demo_assets *assets)
{
    sulfur_status status = sulfur_graphics_clear(target,
        (sulfur_graphics_color){0.02f, 0.04f, 0.08f, 1.0f});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, assets->screen,
            assets->virtual_image, NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white);
    }
    return status;
}

static sulfur_status draw_badge(sulfur_graphics_target *target)
{
    sulfur_status status = sulfur_graphics_clear(target,
        (sulfur_graphics_color){0.02f, 0.05f, 0.10f, 0.91f});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rounded_rect(target, 14.0f, 15.0f,
            142.0f, 80.0f, 15.0f,
            (sulfur_graphics_color){0.28f, 0.60f, 0.85f, 0.86f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "OVERLAP", 32.0f,
            65.0f, 21.0f, 108.0f, white);
    }
    return status;
}

static sulfur_status render_pane(sulfur_pane *pane, const demo_assets *assets,
                                  uint32_t kind, float phase, float aspect)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    switch (kind) {
    case 0U: status = draw_spatial(target, assets, phase, aspect); break;
    case 1U: status = draw_map(target, assets, phase); break;
    case 2U: status = draw_isometric(target, assets); break;
    case 3U: status = draw_virtual_view(target, assets); break;
    case 4U: status = draw_static(target); break;
    case 5U: status = draw_badge(target); break;
    default: status = draw_virtual(target, assets, phase); break;
    }
    sulfur_status end = sulfur_pane_frame_end(pane);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status update_layout(sulfur_pane *panes[6],
                                    sulfur_window_rect prior[6],
                                    sulfur_window_info info, float phase)
{
    uint32_t logical_width = info.logical_width < 900U ? 900U : info.logical_width;
    int32_t map_x = (int32_t)(logical_width / 2U) + 10;
    uint32_t map_width = logical_width - (uint32_t)map_x - 20U;
    sulfur_window_rect next[6] = {
        {24, 70, (uint32_t)map_x - 42U, 470U},
        {map_x, 70, map_width, 260U},
        {map_x + (int32_t)(32.0f * sinf(phase * 0.5f)),
         300, map_width, 350U},
        {45 + (int32_t)(28.0f * sinf(phase)), 490, 320U, 180U},
        {map_x - 180, 565, 320U, 180U},
        {map_x + 32, 106, 170U, 110U},
    };
    for (size_t i = 0U; i < 6U; ++i) {
        if (memcmp(&prior[i], &next[i], sizeof(next[i])) != 0) {
            sulfur_status status = sulfur_pane_set_bounds(panes[i], &next[i]);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            prior[i] = next[i];
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status run_demo(const demo_options *options)
{
    sulfur_window_context *window_context = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *virtual = NULL;
    sulfur_pane *headless_scene = NULL;
    sulfur_pane *base = NULL;
    sulfur_pane *panes[6] = {0};
    sulfur_window_rect prior[6] = {0};
    demo_assets assets = {0};
    bool headless = options->headless;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (!headless) {
        status = sulfur_window_context_create(&window_context);
        if (status == SULFUR_STATUS_UNSUPPORTED) {
            headless = true;
            status = SULFUR_STATUS_SUCCESS;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur Graphics Demo";
        config.width = 1280U;
        config.height = 800U;
        config.min_width = 900U;
        config.min_height = 650U;
        status = sulfur_window_create(window_context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS && headless) {
        status = sulfur_graphics_context_create(&graphics);
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(window_context, &graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_retention_preference(graphics,
                                                           options->retention);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 320U, 180U, &virtual);
    }
    if (status == SULFUR_STATUS_SUCCESS && headless) {
        status = sulfur_pane_create_virtual(graphics, 320U, 180U,
                                             &headless_scene);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = create_assets(graphics, &assets);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_texture(virtual, &assets.virtual_image);
    }
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        status = sulfur_window_get_default_pane(window, &base);
    }
    const sulfur_pane_config configs[6] = {
        {.bounds = {24, 70, 590U, 470U}, .stacking_order = 1, .visible = true},
        {.bounds = {650, 70, 590U, 260U}, .stacking_order = 2, .visible = true},
        {.bounds = {650, 300, 590U, 350U}, .stacking_order = 3, .visible = true},
        {.bounds = {45, 490, 320U, 180U}, .stacking_order = 4, .visible = true},
        {.bounds = {470, 565, 320U, 180U}, .stacking_order = 5,
         .visible = true, .buffered = true},
        {.bounds = {682, 106, 170U, 110U}, .stacking_order = 6, .visible = true},
    };
    for (size_t i = 0U; i < 6U && status == SULFUR_STATUS_SUCCESS &&
         !headless; ++i) {
        status = sulfur_pane_create(window, &configs[i], &panes[i]);
        prior[i] = configs[i].bounds;
    }
    uint32_t limit = options->frames;
    if (headless && limit == 0U) {
        limit = 3U;
    }
    const struct timespec delay = {.tv_nsec = 16000000L};
    for (uint32_t frame = 0U; status == SULFUR_STATUS_SUCCESS &&
         (limit == 0U || frame < limit); ++frame) {
        if (!headless) {
            status = sulfur_window_poll_events(window_context);
            if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
                break;
            }
        }
        float phase = (float)frame * 0.025f;
        status = render_pane(virtual, &assets, 6U, phase, 320.0f / 180.0f);
        if (status == SULFUR_STATUS_SUCCESS && headless) {
            status = render_pane(headless_scene, &assets, frame % 6U, phase,
                                 320.0f / 180.0f);
        }
        if (status != SULFUR_STATUS_SUCCESS || headless) {
            continue;
        }
        sulfur_window_info info = {0};
        status = sulfur_window_get_info(window, &info);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = update_layout(panes, prior, info, phase);
        }
        sulfur_graphics_target *target = NULL;
        bool base_active = false;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(base, &target);
            base_active = status == SULFUR_STATUS_SUCCESS;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){0.035f, 0.05f, 0.09f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_text(target, "SULFUR  /  GRAPHICS DEMO",
                24.0f, 42.0f, 25.0f, 500.0f, white);
        }
        if (base_active) {
            sulfur_status end = sulfur_pane_frame_end(base);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
        for (uint32_t i = 0U; i < 6U && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (i == 4U) {
                status = sulfur_pane_frame_reuse(panes[i]);
                if (status == SULFUR_STATUS_RESOURCE_BUSY) {
                    status = render_pane(panes[i], &assets, i, phase,
                        (float)prior[i].width / (float)prior[i].height);
                }
            } else {
                status = render_pane(panes[i], &assets, i, phase,
                    (float)prior[i].width / (float)prior[i].height);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
        }
        if (status == SULFUR_STATUS_SUCCESS && frame % 120U == 0U) {
            sulfur_window_render_stats stats = {0};
            status = sulfur_window_get_render_stats(window, &stats);
            if (status == SULFUR_STATUS_SUCCESS) {
                printf("frame=%u scale=%.2f direct=%u buffered=%u "
                       "cache_hits=%llu retained_gpu_bytes=%llu\n", frame,
                       info.display_scale, stats.direct_panes,
                       stats.buffered_panes,
                       (unsigned long long)stats.cache_hits,
                       (unsigned long long)stats.retained_gpu_bytes);
            }
        }
        (void)nanosleep(&delay, NULL);
    }
    sulfur_window_destroy(window);
    sulfur_pane_destroy(headless_scene);
    sulfur_pane_destroy(virtual);
    sulfur_status end = destroy_assets(&assets);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = end;
    }
    if (headless && graphics != NULL) {
        end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_window_context_destroy(window_context);
    if (status == SULFUR_STATUS_SUCCESS && headless) {
        printf("Rendered %u headless virtual frames.\n", limit);
    }
    return status;
}

int main(int argc, char **argv)
{
    demo_options options;
    if (!parse_options(argc, argv, &options)) {
        fprintf(stderr, "Usage: graphics_demo [--retention 0.0..1.0] "
                        "[--frames N] [--headless]\n");
        return 2;
    }
    sulfur_status status = run_demo(&options);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Graphics demo failed: %s\n",
                sulfur_status_string(status));
        return 1;
    }
    return 0;
}
