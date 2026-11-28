#define _POSIX_C_SOURCE 200809L

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static sulfur_status wait_for_maximized(sulfur_window_context *context,
                                        sulfur_window *window, bool expected,
                                        bool *reached)
{
    *reached = false;
    const struct timespec delay = {.tv_nsec = 10000000L};
    for (uint32_t attempt = 0U; attempt < 200U; ++attempt) {
        sulfur_status status = sulfur_window_poll_events(context);
        sulfur_window_info actual = {0};
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_info(window, &actual);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (actual.maximized == expected) {
            *reached = true;
            return SULFUR_STATUS_SUCCESS;
        }
        (void)nanosleep(&delay, NULL);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status test_headless_virtual_pane(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *vp1 = NULL;
    sulfur_pane *vp2 = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 128U, 128U, &vp1);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 128U, 128U, &vp2);
    }
    const float quad_pos[] = {0.0f, 0.0f, 128.0f, 0.0f, 128.0f, 128.0f, 0.0f, 128.0f};
    const float quad_uv[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t quad_idx[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_desc quad_desc = {
        .positions = quad_pos, .position_components = 2U, .vertex_count = 4U,
        .texcoords = quad_uv, .indices = quad_idx, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }
    sulfur_graphics_texture *vp1_tex = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_texture(vp1, &vp1_tex);
    }
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    sulfur_graphics_target *target = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(vp1, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        /* Direct feedback loop (vp1 -> vp1) must be rejected. */
        if (sulfur_graphics_draw_textured(target, quad, vp1_tex, NULL,
                SULFUR_GRAPHICS_FILTER_LINEAR, white) != SULFUR_STATUS_INVALID_ARGUMENT) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.15f, 0.25f, 0.45f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 16.0f, 16.0f, 96.0f, 96.0f,
            (sulfur_graphics_color){0.9f, 0.4f, 0.2f, 0.8f});
    }
    sulfur_mat4f projection;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_perspective_f32(1.0f, 1.0f, 1.0f, 10.0f,
                                                  &projection);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f model = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){-0.6f, -0.6f, -3.0f}),
            sulfur_transform_scale_uniform_f32(0.01f));
        status = sulfur_graphics_draw_spatial(target, quad, white, model,
            sulfur_mat4f_identity(), projection,
            (sulfur_graphics_depth_state){.test = true, .write = true});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f model = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){-0.5f, -0.5f, -2.0f}),
            sulfur_transform_scale_uniform_f32(0.01f));
        status = sulfur_graphics_draw_spatial(target, quad,
            (sulfur_graphics_color){0.4f, 0.9f, 0.7f, 1.0f}, model,
            sulfur_mat4f_identity(), projection,
            (sulfur_graphics_depth_state){.test = true, .write = false,
                .cull = SULFUR_GRAPHICS_CULL_BACK, .clockwise_front = true});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_end(vp1);
    }
    /* Composite vp1 into vp2 (virtual -> virtual) without CPU readback. */
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(vp2, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.05f, 0.08f, 0.12f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, quad, vp1_tex, NULL,
                                               SULFUR_GRAPHICS_FILTER_LINEAR, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_mat4f model = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){-0.6f, -0.6f, -3.0f}),
            sulfur_transform_scale_uniform_f32(0.01f));
        status = sulfur_graphics_draw_spatial_textured(target, quad, vp1_tex,
            NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white, model,
            sulfur_mat4f_identity(), projection,
            (sulfur_graphics_depth_state){.test = true, .write = true});
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_pane_set_size(vp1, 64U, 64U) != SULFUR_STATUS_RESOURCE_BUSY) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_end(vp2);
    }
    /* Resize vp1 after vp2 ends and re-render cleanly. */
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_size(vp1, 64U, 64U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(vp1, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.2f, 0.5f, 0.3f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_end(vp1);
    }
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_pane_destroy(vp2);
    sulfur_pane_destroy(vp1);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static sulfur_status test_headless_polygon_geometry(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_geometry *polygon = NULL;
    sulfur_graphics_sprite_geometry *sprite = NULL;
    sulfur_graphics_texture *texture = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    const float positions[] = {
        8.0f, 8.0f, 120.0f, 8.0f, 120.0f, 120.0f, 8.0f, 120.0f,
        40.0f, 40.0f, 40.0f, 88.0f, 88.0f, 88.0f, 88.0f, 40.0f,
    };
    const uint32_t contours[] = {4U, 4U};
    const sulfur_graphics_polygon_desc desc = {
        .positions = positions, .contour_vertex_counts = contours,
        .contour_count = 2U, .generate_texcoords = true,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_offscreen_target_create(graphics, 128U, 128U, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_polygon_create(graphics, &desc, &polygon);
    }
    uint8_t sprite_pixels[16U * 16U * 4U] = {0};
    for (uint32_t y = 2U; y < 14U; ++y) {
        for (uint32_t x = 2U; x < 14U; ++x) {
            sprite_pixels[((size_t)y * 16U + x) * 4U + 3U] =
                x >= 6U && x < 10U && y >= 6U && y < 10U ? 0U : 255U;
        }
    }
    sulfur_graphics_sprite_settings settings = {
        .alpha_threshold = 127U, .max_error = 0.0f,
        .max_vertices = 64U, .edge_padding = 0.0f,
    };
    uint32_t required = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_create(graphics, 16U, 16U,
            sprite_pixels, &settings, &required, &sprite);
    }
    sulfur_graphics_geometry *borrowed = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_get_geometry(sprite, &borrowed);
    }
    bool regenerated = true;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_update(sprite, 16U, 16U,
            sprite_pixels, &settings, &required, &regenerated);
    }
    if (status == SULFUR_STATUS_SUCCESS && regenerated) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    settings.max_vertices = 7U;
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_graphics_sprite_geometry_update(sprite, 16U, 16U, sprite_pixels,
            &settings, &required, &regenerated) != SULFUR_STATUS_INVALID_RANGE) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_graphics_geometry *still_borrowed = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_get_geometry(sprite, &still_borrowed);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (required != 8U || still_borrowed != borrowed)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    settings.max_vertices = 64U;
    sprite_pixels[((size_t)2U * 16U + 2U) * 4U + 3U] = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_update(sprite, 16U, 16U,
            sprite_pixels, &settings, &required, &regenerated);
    }
    if (status == SULFUR_STATUS_SUCCESS && !regenerated) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_get_geometry(sprite, &borrowed);
    }
    if (status == SULFUR_STATUS_SUCCESS && borrowed == still_borrowed) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    still_borrowed = borrowed;
    settings.edge_padding = 1.0f;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_update(sprite, 16U, 16U,
            sprite_pixels, &settings, &required, &regenerated);
    }
    if (status == SULFUR_STATUS_SUCCESS && !regenerated) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_sprite_geometry_get_geometry(sprite, &borrowed);
    }
    if (status == SULFUR_STATUS_SUCCESS && borrowed == still_borrowed) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    const uint8_t pixel[] = {255U, 100U, 70U, 255U};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 1U, 1U, pixel, &texture);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(target, 128U, 128U, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.1f, 0.1f, 0.1f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, polygon, texture, NULL,
            SULFUR_GRAPHICS_FILTER_NEAREST,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, borrowed, texture, NULL,
            SULFUR_GRAPHICS_FILTER_NEAREST,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_end(target);
    }
    sulfur_graphics_target_destroy(target);
    if (sprite != NULL) {
        sulfur_status destroyed = sulfur_graphics_sprite_geometry_destroy(sprite);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    if (polygon != NULL) {
        sulfur_status destroyed = sulfur_graphics_geometry_destroy(polygon);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    if (texture != NULL) {
        sulfur_status destroyed = sulfur_graphics_texture_destroy(texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    if (graphics != NULL) {
        sulfur_status destroyed = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    return status;
}

static sulfur_status test_buffered_pane(sulfur_window *window,
                                        sulfur_graphics_context *graphics)
{
    sulfur_pane *pane = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_texture *texture = NULL;
    const sulfur_pane_config config = {
        .bounds = {80, 75, 120U, 120U},
        .stacking_order = 2, .visible = true, .buffered = true,
    };
    sulfur_status status = sulfur_pane_create(window, &config, &pane);
    const float positions[] = {0.0f, 0.0f, 120.0f, 0.0f,
                               120.0f, 120.0f, 0.0f, 120.0f};
    const float texcoords[] = {0.0f, 0.0f, 1.0f, 0.0f,
                               1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_desc desc = {
        .positions = positions, .position_components = 2U,
        .vertex_count = 4U, .texcoords = texcoords,
        .indices = indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const uint8_t pixels[16] = {
        255U, 0U, 0U, 255U, 0U, 255U, 0U, 128U,
        0U, 0U, 255U, 128U, 255U, 255U, 255U, 0U,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &desc, &quad);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 2U, 2U, pixels, &texture);
    }
    sulfur_graphics_target *target = NULL;
    for (uint32_t frame = 0U; frame < 4U && status == SULFUR_STATUS_SUCCESS; ++frame) {
        if (frame == 1U) {
            sulfur_window_rect bounds = config.bounds;
            bounds.x += 40;
            status = sulfur_pane_set_bounds(pane, &bounds);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_pane_set_stacking_order(pane, 4);
            }
        }
        if (frame == 2U) {
            status = sulfur_graphics_texture_update(texture,
                (sulfur_graphics_image_region){0U, 0U, 2U, 2U}, pixels);
        }
        if (frame == 3U) {
            sulfur_window_rect bounds = config.bounds;
            bounds.width = 140U;
            status = sulfur_pane_set_bounds(pane, &bounds);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_status reuse = sulfur_pane_frame_reuse(pane);
            if (frame == 1U) {
                status = reuse;
            } else if (reuse != SULFUR_STATUS_RESOURCE_BUSY) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && frame != 1U) {
            status = sulfur_pane_frame_begin(pane, &target);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_clear(target,
                    (sulfur_graphics_color){0.0f, 0.0f, 0.0f, 0.0f});
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_draw_textured(target, quad, texture,
                    NULL, SULFUR_GRAPHICS_FILTER_LINEAR,
                    (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_pane_frame_end(pane);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
        }
    }
    sulfur_pane_render_stats stats = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_render_stats(pane, &stats);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (stats.render_count != 3U || stats.reuse_count != 1U)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_pane_destroy(pane);
    if (texture != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static sulfur_status test_hybrid_pane(sulfur_window *window,
                                      sulfur_graphics_context *graphics,
                                      sulfur_graphics_geometry *triangle)
{
    sulfur_pane *pane = NULL;
    const sulfur_pane_config config = {
        .bounds = {125, 95, 180U, 150U},
        .stacking_order = 5, .visible = true,
    };
    sulfur_status status = sulfur_pane_create(window, &config, &pane);
    for (uint32_t mode = 0U; mode < 3U && status == SULFUR_STATUS_SUCCESS; ++mode) {
        status = sulfur_graphics_set_retention_preference(graphics,
            mode == 0U ? 1.0f : 0.0f);
        if (status == SULFUR_STATUS_SUCCESS && mode == 2U) {
            status = sulfur_pane_set_retention_override(pane, 1.0f);
        }
        sulfur_graphics_target *target = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS && mode != 0U &&
            sulfur_pane_frame_reuse(pane) != SULFUR_STATUS_RESOURCE_BUSY) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(pane, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target,
                -1.0f, 1.0f, -1.0f, 1.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw(target, triangle,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 0.8f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(pane);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
        }
        sulfur_pane_info info = {0};
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_get_info(pane, &info);
        }
        if (status == SULFUR_STATUS_SUCCESS && info.buffered != (mode != 1U)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    sulfur_pane_destroy(pane);
    sulfur_status reset = sulfur_graphics_set_retention_preference(graphics, 0.0f);
    return status == SULFUR_STATUS_SUCCESS ? reset : status;
}

static sulfur_status test_textured_frames(sulfur_window *window,
                                          sulfur_graphics_context *graphics)
{
    uint8_t atlas[64U * 64U * 4U];
    for (uint32_t y = 0U; y < 64U; ++y) {
        for (uint32_t x = 0U; x < 64U; ++x) {
            uint8_t *p = &atlas[((size_t)y * 64U + x) * 4U];
            if (x < 32U && y < 32U) {
                bool light = ((x / 4U) + (y / 4U)) % 2U == 0U;
                p[0] = light ? 255U : 40U;
                p[1] = light ? 200U : 80U;
                p[2] = light ? 90U : 160U;
                p[3] = 255U;
            } else {
                p[0] = (uint8_t)(x * 4U);
                p[1] = (uint8_t)(y * 4U);
                p[2] = 220U;
                p[3] = (x >= 32U && y < 32U) ? 128U : 0U;
            }
        }
    }
    sulfur_graphics_texture *invalid_tex = NULL;
    if (sulfur_graphics_texture_create(graphics, 0U, 64U, atlas, &invalid_tex) !=
            SULFUR_STATUS_INVALID_ARGUMENT || invalid_tex != NULL) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_graphics_texture *texture = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_geometry *triangle = NULL;
    sulfur_status status = sulfur_graphics_texture_create(graphics, 64U, 64U,
                                                          atlas, &texture);
    const float quad_pos[] = {0.0f, 0.0f, 120.0f, 0.0f, 120.0f, 120.0f, 0.0f, 120.0f};
    const float quad_uv[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t quad_idx[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_desc quad_desc = {
        .positions = quad_pos, .position_components = 2U, .vertex_count = 4U,
        .texcoords = quad_uv, .indices = quad_idx, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const float tri_pos[] = {160.0f, 120.0f, 220.0f, 0.0f, 280.0f, 120.0f};
    const float tri_uv[] = {0.0f, 1.0f, 0.5f, 0.0f, 1.0f, 1.0f};
    const sulfur_graphics_geometry_desc tri_desc = {
        .positions = tri_pos, .position_components = 2U, .vertex_count = 3U,
        .texcoords = tri_uv, .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &tri_desc, &triangle);
    }
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    const sulfur_graphics_color tinted = {0.8f, 0.9f, 1.0f, 0.75f};
    const sulfur_graphics_image_region checker = {0U, 0U, 32U, 32U};
    const sulfur_graphics_image_region sprite = {32U, 0U, 32U, 32U};
    sulfur_graphics_target *target = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(window, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.1f, 0.12f, 0.18f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, quad, texture, &checker,
                                               SULFUR_GRAPHICS_FILTER_NEAREST, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, triangle, texture, &sprite,
                                               SULFUR_GRAPHICS_FILTER_LINEAR, tinted);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (sulfur_graphics_texture_update(texture, sprite, atlas) !=
             SULFUR_STATUS_RESOURCE_BUSY ||
         sulfur_graphics_texture_destroy(texture) !=
             SULFUR_STATUS_RESOURCE_BUSY)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(window);
    }
    uint8_t patch[32U * 32U * 4U];
    memset(patch, 200, sizeof(patch));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_update(texture, sprite, patch);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(window, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, quad, texture, NULL,
                                               SULFUR_GRAPHICS_FILTER_LINEAR, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, triangle, texture, &sprite,
                                               SULFUR_GRAPHICS_FILTER_NEAREST, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(window);
    }
    if (triangle != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(triangle);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    if (quad != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    if (texture != NULL) {
        sulfur_status destroy_status = sulfur_graphics_texture_destroy(texture);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    return status;
}

static sulfur_status test_window_virtual_pane(sulfur_window *window,
                                              sulfur_graphics_context *graphics)
{
    sulfur_pane *vp = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_graphics_texture *vp_tex = NULL;
    sulfur_status status = sulfur_pane_create_virtual(graphics, 128U, 128U, &vp);
    const float quad_pos[] = {
        -0.8f, -0.8f, 0.8f, -0.8f, 0.8f, 0.8f, -0.8f, 0.8f,
    };
    const float quad_uv[] = {
        0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f,
    };
    const uint32_t quad_idx[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_desc quad_desc = {
        .positions = quad_pos, .position_components = 2U, .vertex_count = 4U,
        .texcoords = quad_uv, .indices = quad_idx, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_texture(vp, &vp_tex);
    }
    sulfur_graphics_target *target = NULL;
    const sulfur_graphics_color white = {1.0f, 1.0f, 1.0f, 1.0f};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(vp, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.15f, 0.25f, 0.4f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 16.0f, 16.0f, 96.0f, 96.0f,
            (sulfur_graphics_color){0.95f, 0.55f, 0.2f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_end(vp);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(window, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.08f, 0.09f, 0.12f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, -1.0f, 1.0f, -1.0f, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, quad, vp_tex, NULL,
                                               SULFUR_GRAPHICS_FILTER_LINEAR, white);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_image_region sub = {16U, 16U, 96U, 96U};
        status = sulfur_graphics_draw_textured(target, quad, vp_tex, &sub,
                                               SULFUR_GRAPHICS_FILTER_NEAREST,
                                               (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 0.5f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(window);
    }
    if (quad != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    sulfur_pane_destroy(vp);
    return status;
}

static sulfur_status test_pane_frames(sulfur_window *window,
                                      sulfur_graphics_geometry *triangle,
                                      sulfur_graphics_geometry *indexed)
{
    sulfur_pane *base = NULL;
    sulfur_pane *back = NULL;
    sulfur_pane *front = NULL;
    sulfur_pane *hidden = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_window_get_default_pane(window, &base);
    sulfur_pane_config config = {
        .bounds = {.x = 30, .y = 40, .width = 240U, .height = 190U},
        .stacking_order = 1,
        .visible = true,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &config, &back);
    }
    config.stacking_order = 2;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &config, &front);
    }
    config.stacking_order = 3;
    config.visible = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(window, &config, &hidden);
    }
    for (uint32_t frame = 0U; frame < 2U && status == SULFUR_STATUS_SUCCESS; ++frame) {
        if (frame != 0U) {
            sulfur_window_rect moved = {.x = 80, .y = 70,
                                         .width = 240U, .height = 190U};
            status = sulfur_pane_set_bounds(front, &moved);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_pane_set_stacking_order(front, -1);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_pane_set_visible(hidden, true);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(front, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_graphics_target *nested = target;
            if (sulfur_pane_frame_begin(back, &nested) != SULFUR_STATUS_RESOURCE_BUSY ||
                nested != NULL || sulfur_window_frame_end(window) !=
                    SULFUR_STATUS_RESOURCE_BUSY) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){.red = 0.9f, .alpha = 0.25f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_clip(target, 12.0f, 15.0f, 180.0f, 140.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target,
                -1.0f, 1.0f, -1.0f, 1.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw(target, triangle,
                (sulfur_graphics_color){.red = 1.0f, .green = 1.0f,
                                         .blue = 1.0f, .alpha = 0.8f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(front);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(back, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){.blue = 0.7f, .alpha = 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_orthographic(target,
                -1.0f, 1.0f, -1.0f, 1.0f);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw(target, indexed,
                (sulfur_graphics_color){.red = 0.8f, .green = 0.4f,
                                         .blue = 0.7f, .alpha = 0.8f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(back);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(hidden, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){.red = 1.0f, .alpha = 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(hidden);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_begin(base, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(target,
                (sulfur_graphics_color){.red = 0.1f, .green = 0.1f,
                                         .blue = 0.1f, .alpha = 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_frame_end(base);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
        }
    }
    sulfur_pane_destroy(hidden);
    sulfur_pane_destroy(front);
    sulfur_pane_destroy(back);
    if (status != SULFUR_STATUS_SUCCESS && target != NULL) {
        (void)sulfur_graphics_end(target);
    }
    return status;
}

static sulfur_status test_headless_text_rendering(void)
{
    sulfur_graphics_context *graphics = NULL;
    sulfur_pane *vp = NULL;
    sulfur_graphics_font *font = NULL;
    sulfur_graphics_texture *tex = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_status status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_get_default_font(graphics, &font);
    }
    if (status == SULFUR_STATUS_UNSUPPORTED) {
        (void)sulfur_graphics_context_destroy(graphics);
        return SULFUR_STATUS_SUCCESS;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_virtual(graphics, 320U, 200U, &vp);
    }
    uint8_t rgba[8U * 8U * 4U];
    memset(rgba, 180, sizeof(rgba));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(graphics, 8U, 8U, rgba, &tex);
    }
    const float quad_pos[] = {10.0f, 10.0f, 310.0f, 10.0f, 310.0f, 190.0f, 10.0f, 190.0f};
    const float quad_uv[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t quad_idx[] = {0U, 1U, 2U, 0U, 2U, 3U};
    const sulfur_graphics_geometry_desc quad_desc = {
        .positions = quad_pos, .position_components = 2U, .vertex_count = 4U,
        .texcoords = quad_uv, .indices = quad_idx, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad_desc, &quad);
    }
    sulfur_graphics_font_metrics metrics = {0};
    float measured = 0.0f;
    bool has_a = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_font_get_metrics(font, 20.0f, &metrics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_font_measure(font, "Sulfur Text", 20.0f, &measured);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_font_has_glyph(font, 'A', &has_a);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (metrics.line_height <= 0.0f || measured <= 0.0f || !has_a)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_graphics_target *target = NULL;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_begin(vp, &target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(target,
            (sulfur_graphics_color){0.08f, 0.10f, 0.14f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, quad, tex, NULL,
            SULFUR_GRAPHICS_FILTER_LINEAR,
            (sulfur_graphics_color){0.2f, 0.3f, 0.5f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(target, font, "Sulfur Text",
            20.0f, 50.0f, 20.0f, 0.0f, SULFUR_GRAPHICS_TEXT_LEFT,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(target, font, "Caf\xC3\xA9",
            20.0f, 90.0f, 16.0f, 280.0f, SULFUR_GRAPHICS_TEXT_CENTER,
            (sulfur_graphics_color){0.9f, 0.8f, 0.4f, 0.7f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_mapping(target,
            sulfur_transform_rotate_z_f32(0.15f));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_font_text(target, font, "Rotated",
            160.0f, 140.0f, 18.0f, 0.0f, SULFUR_GRAPHICS_TEXT_RIGHT,
            (sulfur_graphics_color){0.4f, 0.9f, 0.6f, 0.9f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_frame_end(vp);
    }
    if (quad != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(quad);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (tex != NULL) {
        sulfur_status end = sulfur_graphics_texture_destroy(tex);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_pane_destroy(vp);
    if (graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

int main(void)
{
    sulfur_status headless_status = test_headless_virtual_pane();
    if (headless_status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Headless virtual pane test failed: %s\n",
                sulfur_status_string(headless_status));
        return 1;
    }
    headless_status = test_headless_polygon_geometry();
    if (headless_status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Headless polygon test failed: %s\n",
                sulfur_status_string(headless_status));
        return 1;
    }
    headless_status = test_headless_text_rendering();
    if (headless_status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Headless text rendering test failed: %s\n",
                sulfur_status_string(headless_status));
        return 1;
    }
    sulfur_window_context *context = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    if (status == SULFUR_STATUS_UNSUPPORTED) {
        puts("SKIP: no Wayland compositor is available");
        return 0;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Wayland context failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    sulfur_graphics_context *graphics = NULL;
    status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_native native = {0};
        float text_width = 0.0f;
        status = sulfur_graphics_get_native(graphics, &native);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_text_measure(graphics, "Sulfur", 13.5f,
                                                  &text_width);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            (native.instance == VK_NULL_HANDLE || text_width <= 0.0f ||
             !isfinite(sulfur_graphics_text_baseline(graphics, 0.0f, 40.0f,
                                                      13.5f)))) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        sulfur_status destroy_status = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    sulfur_window *first = NULL;
    sulfur_window *second = NULL;
    sulfur_window *borderless = NULL;
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur integration";
    config.width = 640U;
    config.height = 480U;
    status = sulfur_window_create(context, NULL, &first);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &second);
    }
    config.title = "Sulfur borderless integration";
    config.decorated = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &borderless);
    }
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    bool event_loop_attached = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_context_create(NULL, &events);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_create(events, NULL, &loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_attach_event_loop(context, loop);
        event_loop_attached = status == SULFUR_STATUS_SUCCESS;
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_window_poll_events(context) != SULFUR_STATUS_RESOURCE_BUSY) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_wait_timeout(loop, 1000000U);
    }
    if (event_loop_attached) {
        sulfur_status detach_status = sulfur_window_detach_event_loop(context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = detach_status;
        }
    }
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    sulfur_graphics_context *shared_graphics = NULL;
    sulfur_graphics_native shared_native = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(context, &shared_graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_get_native(shared_graphics, &shared_native);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        (shared_native.device == VK_NULL_HANDLE ||
         shared_native.queue == VK_NULL_HANDLE)) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_graphics_target *frame_target = NULL;
    sulfur_graphics_geometry *triangle = NULL;
    sulfur_graphics_geometry *indexed = NULL;
    const float triangle_positions[] = {
        -0.8f, -0.7f, -0.2f, -0.7f, -0.5f, 0.5f,
    };
    const float triangle_colors[] = {
        1.0f, 0.0f, 0.0f, 1.0f,
        0.0f, 1.0f, 0.0f, 1.0f,
        0.0f, 0.0f, 1.0f, 0.6f,
    };
    const sulfur_graphics_geometry_desc triangle_desc = {
        .positions = triangle_positions, .position_components = 2U,
        .vertex_count = 3U, .colors = triangle_colors,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    const float indexed_positions[] = {
        0.1f, -0.5f, 0.0f, 0.7f, -0.5f, 0.0f,
        0.7f, 0.5f, 0.0f, 0.1f, 0.5f, 0.0f,
    };
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    sulfur_graphics_geometry_desc indexed_desc = {
        .positions = indexed_positions, .position_components = 3U,
        .vertex_count = 4U, .indices = indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint32_t bad_indices[] = {0U, 1U, 2U, 0U, 2U, 4U};
        indexed_desc.indices = bad_indices;
        sulfur_graphics_geometry *invalid = NULL;
        if (sulfur_graphics_geometry_create(shared_graphics, &indexed_desc, &invalid) !=
                SULFUR_STATUS_INVALID_ARGUMENT || invalid != NULL) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        indexed_desc.indices = indices;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(shared_graphics, &triangle_desc,
                                                 &triangle);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(shared_graphics, &indexed_desc,
                                                 &indexed);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(first, &frame_target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_target *duplicate_target = frame_target;
        if (sulfur_window_frame_begin(first, &duplicate_target) !=
                SULFUR_STATUS_RESOURCE_BUSY || duplicate_target != NULL) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (sulfur_graphics_clear(frame_target,
                (sulfur_graphics_color){.alpha = 2.0f}) !=
                SULFUR_STATUS_INVALID_ARGUMENT) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(frame_target,
            (sulfur_graphics_color){.red = 0.2f, .green = 0.3f,
                                     .blue = 0.5f, .alpha = 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(frame_target,
            -1.0f, 1.0f, -1.0f, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(frame_target, triangle,
            (sulfur_graphics_color){.red = 1.0f, .green = 1.0f,
                                     .blue = 1.0f, .alpha = 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_graphics_geometry_destroy(triangle) != SULFUR_STATUS_RESOURCE_BUSY) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(frame_target, 10.0f, 10.0f,
            30.0f, 30.0f, (sulfur_graphics_color){.red = 0.8f, .alpha = 0.5f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(frame_target, indexed,
            (sulfur_graphics_color){.green = 0.7f, .blue = 0.8f, .alpha = 0.5f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(frame_target, triangle,
            (sulfur_graphics_color){.red = 1.0f, .green = 1.0f,
                                     .blue = 1.0f, .alpha = 0.2f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(first);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(first, &frame_target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(frame_target,
            -1.0f, 1.0f, -1.0f, 1.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw(frame_target, indexed,
            (sulfur_graphics_color){.red = 0.9f, .blue = 0.4f, .alpha = 0.7f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(first);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_pane_frames(first, triangle, indexed);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_textured_frames(first, shared_graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_window_virtual_pane(first, shared_graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_buffered_pane(first, shared_graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = test_hybrid_pane(first, shared_graphics, triangle);
    }
    if (status != SULFUR_STATUS_SUCCESS && frame_target != NULL) {
        (void)sulfur_graphics_end(frame_target);
    }
    if (indexed != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(indexed);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    if (triangle != NULL) {
        sulfur_status destroy_status = sulfur_graphics_geometry_destroy(triangle);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroy_status;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_graphics_clear(frame_target,
            (sulfur_graphics_color){.alpha = 1.0f}) != SULFUR_STATUS_INVALID_ARGUMENT) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_begin(frame_target, 0U, 0U, 1U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_end(frame_target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(second, &frame_target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(frame_target,
            (sulfur_graphics_color){.red = 0.5f, .green = 0.2f,
                                     .blue = 0.3f, .alpha = 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(second);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_native after_frames = {0};
        status = sulfur_graphics_get_native(shared_graphics, &after_frames);
        if (status == SULFUR_STATUS_SUCCESS &&
            (after_frames.device != shared_native.device ||
             after_frames.queue != shared_native.queue)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_set_size_limits(second, 300U, 200U, 1000U, 800U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_set_title(second,
            "A long Sulfur window title that should end in an ellipsis before it "
            "reaches the minimize, maximize, restore, and close buttons");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_set_title(second, "Sulfur updated");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_info info = {0};
        sulfur_window_info actual = {0};
        status = sulfur_window_get_requested_info(second, &info);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_info(second, &actual);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            (strcmp(info.title, "Sulfur updated") != 0 ||
             strcmp(actual.title, "Sulfur updated") != 0 ||
             info.width != 640U || info.height != 480U ||
             info.min_width != 300U || info.max_height != 800U ||
             !info.decorated)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_info actual = {0};
        sulfur_pane *pane = NULL;
        sulfur_pane_info pane_info = {0};
        status = sulfur_window_get_info(first, &actual);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_default_pane(first, &pane);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_get_info(pane, &pane_info);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            (!actual.decorated || strcmp(actual.title, "Sulfur") != 0 ||
             pane_info.bounds.x != 0 || pane_info.bounds.y != 0 ||
             pane_info.bounds.width != actual.logical_width ||
             pane_info.bounds.height != actual.logical_height ||
             (actual.outer_width == 0U && actual.outer_height != 0U) ||
             (actual.outer_width != 0U &&
              (actual.outer_width <= actual.logical_width ||
               actual.outer_height <= actual.logical_height)))) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_info requested = {0};
        sulfur_window_info actual = {0};
        sulfur_pane *pane = NULL;
        sulfur_pane_info pane_info = {0};
        status = sulfur_window_get_requested_info(borderless, &requested);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_info(borderless, &actual);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_default_pane(borderless, &pane);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_get_info(pane, &pane_info);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            (requested.decorated || strcmp(requested.title, config.title) != 0 ||
             pane_info.bounds.width != actual.logical_width ||
             pane_info.bounds.height != actual.logical_height ||
             (!actual.decorated &&
              (actual.outer_width != actual.logical_width ||
               actual.outer_height != actual.logical_height)))) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_poll_events(context);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_set_maximized(first, true);
    }
    bool maximized = false;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = wait_for_maximized(context, first, true, &maximized);
    }
    if (status == SULFUR_STATUS_SUCCESS && maximized) {
        sulfur_window_info actual = {0};
        sulfur_pane *pane = NULL;
        sulfur_pane_info pane_info = {0};
        status = sulfur_window_get_info(first, &actual);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_default_pane(first, &pane);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_get_info(pane, &pane_info);
        }
        if (status == SULFUR_STATUS_SUCCESS &&
            (!actual.maximized || pane_info.bounds.width != actual.logical_width ||
             pane_info.bounds.height != actual.logical_height)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_begin(first, &frame_target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_clear(frame_target,
                (sulfur_graphics_color){.red = 0.3f, .green = 0.4f,
                                         .blue = 0.6f, .alpha = 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(first);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_set_maximized(first, false);
        }
        bool restored = false;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = wait_for_maximized(context, first, false, &restored);
        }
        if (status == SULFUR_STATUS_SUCCESS && restored) {
            status = sulfur_window_frame_begin(first, &frame_target);
        }
        if (status == SULFUR_STATUS_SUCCESS && restored) {
            status = sulfur_graphics_clear(frame_target,
                (sulfur_graphics_color){.red = 0.2f, .green = 0.3f,
                                         .blue = 0.5f, .alpha = 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && restored) {
            status = sulfur_window_frame_end(first);
        }
        if (status == SULFUR_STATUS_SUCCESS && restored) {
            puts("Wayland maximize/restore and swapchain resize exercised");
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_request_close(first);
        if (!sulfur_window_should_close(first) || sulfur_window_should_close(second)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_request_minimize(borderless);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_poll_events(context);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_begin(borderless, &frame_target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_clear(frame_target,
            (sulfur_graphics_color){.red = 0.1f, .green = 0.1f,
                                     .blue = 0.1f, .alpha = 1.0f});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_frame_end(borderless);
    }
    sulfur_window_destroy(first);
    sulfur_window_destroy(second);
    sulfur_window_destroy(borderless);
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Window integration failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
