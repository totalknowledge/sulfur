#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/showcase.h"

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

static const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};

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
    const sulfur_graphics_geometry_description cube_desc = {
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
    const sulfur_graphics_geometry_description tile_desc = {
        .positions = &tile_positions[0][0], .position_components = 2U,
        .vertex_count = 4U, .indices = quad_indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const sulfur_graphics_geometry_description screen_desc = {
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

static sulfur_status draw_content(sulfur_graphics_target *target, const demo_assets *assets,
    uint32_t kind, float phase, float aspect)
{
    sulfur_status status;
    switch (kind) {
    case 0U: status = draw_spatial(target, assets, phase, aspect); break;
    case 1U: status = draw_map(target, assets, phase); break;
    case 2U: status = draw_isometric(target, assets); break;
    case 3U: status = draw_virtual_view(target, assets); break;
    case 4U: status = draw_static(target); break;
    case 5U: status = draw_badge(target); break;
    default: status = draw_virtual(target, assets, phase); break;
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
    status = draw_content(target, assets, kind, phase, aspect);
    sulfur_status end = sulfur_pane_frame_end(pane);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

typedef struct graphics_demo {
    demo_assets assets;
    sulfur_pane *virtual_pane;
    sulfur_pane *panes[6];
} graphics_demo;

static const sulfur_pane_configuration configs[6] = {
        {.bounds = {24, 70, 590U, 470U}, .stacking_order = 1, .visible = true},
        {.bounds = {650, 70, 590U, 260U}, .stacking_order = 2, .visible = true},
        {.bounds = {650, 300, 590U, 350U}, .stacking_order = 3, .visible = true},
        {.bounds = {45, 490, 320U, 180U}, .stacking_order = 4, .visible = true},
        {.bounds = {470, 565, 320U, 180U}, .stacking_order = 5,
         .visible = true, .buffered = true},
        {.bounds = {682, 106, 170U, 110U}, .stacking_order = 6, .visible = true},
    };

static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    graphics_demo *demo = calloc(1, sizeof(*demo));
    if (demo == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    *state = demo;
    sulfur_graphics_context *graphics = frame->graphics;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    status = sulfur_pane_create_virtual(graphics, 320, 180, &demo->virtual_pane);
    if (status == SULFUR_STATUS_SUCCESS) status = create_assets(graphics, &demo->assets);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_pane_get_texture(demo->virtual_pane, &demo->assets.virtual_image);
    for (unsigned i = 0; frame->window != NULL && i < 6 && status == SULFUR_STATUS_SUCCESS; ++i)
        status = showcase_create_pane(frame, &configs[i], 1280, 750, &demo->panes[i]);
    return status;
}

static sulfur_status prepare_demo(void *state, const showcase_frame *frame)
{
    graphics_demo *demo = state;
    return render_pane(demo->virtual_pane, &demo->assets, 6, (float)frame->number * .025f, 320.f / 180);
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    graphics_demo *demo = state;
    if (frame->window == NULL) {
        const sulfur_status status = sulfur_graphics_set_orthographic(frame->target, 0, 320, 0, 180);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        return draw_content(frame->target, &demo->assets, frame->number % 6,
            (float)frame->number * .025f, 320.f / 180);
    }
    return sulfur_graphics_clear(frame->target, (sulfur_graphics_color){.035f, .05f, .09f, 1});
}

static sulfur_status draw_panes(void *state, const showcase_frame *frame)
{
    graphics_demo *demo = state;
    const float phase = (float)frame->number * .025f;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (unsigned i = 0; i < 6 && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_window_rect bounds = configs[i].bounds;
        bounds.y -= 40;
        if (i == 2) bounds.x += (int32_t)(32 * sinf(phase * .5f));
        if (i == 3) bounds.x += (int32_t)(28 * sinf(phase));
        status = showcase_position_pane(frame, demo->panes[i], bounds, 1280, 750);
        if (status != SULFUR_STATUS_SUCCESS) break;
        if (i == 4) {
            status = sulfur_pane_frame_reuse(demo->panes[i]);
            if (status == SULFUR_STATUS_SUCCESS) continue;
            if (status != SULFUR_STATUS_RESOURCE_BUSY) break;
        }
        status = render_pane(demo->panes[i], &demo->assets, i, phase, (float)bounds.width / bounds.height);
    }
    if (status == SULFUR_STATUS_SUCCESS && frame->number % 120 == 0) {
        sulfur_window_render_stats stats = {0};
        status = sulfur_window_get_render_stats(frame->window, &stats);
        if (status == SULFUR_STATUS_SUCCESS)
            printf("Frame %u, scale %.2f, direct %u, buffered %u, cache hits %llu, retained GPU bytes %llu\n",
                frame->number, frame->window_info.display_scale, stats.direct_panes, stats.buffered_panes,
                (unsigned long long)stats.cache_hits, (unsigned long long)stats.retained_gpu_bytes);
    }
    return status;
}

static sulfur_status close_demo(void *state)
{
    graphics_demo *demo = state;
    for (unsigned i = 0; i < 6; ++i) sulfur_pane_destroy(demo->panes[i]);
    sulfur_pane_destroy(demo->virtual_pane);
    const sulfur_status status = destroy_assets(&demo->assets);
    free(demo);
    return status;
}

const showcase_demo showcase_graphics_demo = {
    .open = open_demo, .draw = draw_demo, .close = close_demo, .prepare = prepare_demo, .draw_panes = draw_panes,
};

static sulfur_status draw_charts(void *state, const showcase_frame *frame)
{
    (void)state;
    static const sulfur_vec2d solar[] = {
        {0, 0}, {2, 0}, {4, 0}, {6, 0.3}, {8, 2.4}, {10, 4.9}, {12, 6.2},
        {14, 5.7}, {16, 3.1}, {18, 0.8}, {20, 0}, {22, 0}, {24, 0},
    };
    static const sulfur_vec2d demand[] = {
        {0, 1.2}, {2, 0.8}, {4, 0.8}, {6, 1.6}, {8, 3.4}, {10, 2.6}, {12, 2.4},
        {14, 1.9}, {16, 2.8}, {18, 4.1}, {20, 3.7}, {22, 2.2}, {24, 1.3},
    };
    static const sulfur_vec2d output[] = {
        {55, 0.3}, {110, 0.8}, {150, 0.8}, {170, 1.3}, {220, 1.4}, {250, 1.9}, {285, 1.6},
        {310, 2.4}, {350, 2.1}, {380, 2.8}, {410, 2.5}, {450, 3.1}, {495, 3.6}, {520, 3.1},
        {548, 3.8}, {570, 3.4}, {610, 4.1}, {650, 4.7}, {675, 4.3}, {700, 4.9}, {730, 4.6},
        {780, 5.1}, {815, 5.8}, {850, 5.4}, {880, 6.1}, {910, 5.7}, {950, 6.2},
    };
    static const sulfur_vec2d tariff[] = {
        {0, 8}, {6, 16}, {10, 12}, {16, 28}, {20, 16}, {22, 8}, {24, 8},
    };
    enum { readings = sizeof(solar) / sizeof(*solar) };
    static_assert(readings == sizeof(demand) / sizeof(*demand));
    sulfur_vec2d surplus[readings - 2];
    for (size_t i = 1; i < readings - 1; ++i) {
        surplus[i - 1] = (sulfur_vec2d){solar[i].x, solar[i].y - demand[i].y};
    }
    const sulfur_graphics_color mint = {.23f, .88f, .73f, 1}, amber = {1, .72f, .32f, 1};
    const sulfur_graphics_color muted = {.69f, .76f, .84f, 1};
    const sulfur_graphics_chart_series power[] = {
        {SULFUR_GRAPHICS_CHART_LINE, solar, readings, mint, 3},
        {SULFUR_GRAPHICS_CHART_LINE, demand, readings, amber, 3},
    };
    const sulfur_graphics_chart_series net = {
        SULFUR_GRAPHICS_CHART_BAR, surplus, readings - 2, {.37f, .7f, 1, 1}, 1.35f,
    };
    const sulfur_graphics_chart_series response = {
        SULFUR_GRAPHICS_CHART_SCATTER, output, sizeof(output) / sizeof(*output), mint, 8,
    };
    const sulfur_graphics_chart_series rate = {
        SULFUR_GRAPHICS_CHART_STEP, tariff, sizeof(tariff) / sizeof(*tariff), {.77f, .65f, 1, 1}, 3,
    };
    sulfur_graphics_chart charts[] = {
        {.series = power, .series_count = 2, .y_max = 8},
        {.series = &net, .series_count = 1, .x_max = 24, .y_min = -4, .y_max = 4},
        {.series = &response, .series_count = 1, .x_max = 1000, .y_max = 8},
        {.series = &rate, .series_count = 1, .y_max = 32},
    };
    const char *titles[] = {"Power", "Net export", "Panel output", "Electricity price"};
    const char *units[] = {"kW by hour", "kW by hour (negative values show imports)",
        "kW by solar irradiance (W/m²)", "Cents per kWh by hour"};
    sulfur_graphics_target *target = frame->target;
    const float scale = fminf(frame->width / 1120.f, frame->height / 680.f);
    const float width = frame->width / scale, height = frame->height / scale;
    const float panel_width = (width - 60) / 2, panel_height = (height - 60) / 2;
    sulfur_status status = sulfur_graphics_set_orthographic(target, 0, width, 0, height);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target, (sulfur_graphics_color){.036f, .049f, .075f, 1});
    }
    for (size_t i = 0; i < sizeof(charts) / sizeof(*charts) && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float x = 20 + (i % 2) * (panel_width + 20);
        const float y = 20 + (i / 2) * (panel_height + 20);
        status = sulfur_graphics_fill_rounded_rect(target, x, y, panel_width, panel_height, 14,
            (sulfur_graphics_color){.075f, .105f, .157f, 1});
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_text(target, titles[i], x + 24, y + 34, 22, panel_width - 48, white);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_text(target, units[i], x + 24, y + 57, 15, panel_width - 48, muted);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            charts[i].label_size = 14;
            charts[i].axis_color = muted;
            status = sulfur_graphics_draw_chart(target, &charts[i], x + 24, y + 76, panel_width - 48, panel_height - 96);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "Solar", panel_width - 137, 53, 16, 60, mint);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "Demand", panel_width - 73, 53, 16, 76, amber);
    }
    return status;
}

const showcase_demo showcase_charts = {.draw = draw_charts};
