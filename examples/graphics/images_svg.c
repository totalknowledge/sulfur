#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/images.h"

#include <math.h>
#include <string.h>

static const sulfur_graphics_color white_color = {1.f, 1.f, 1.f, 1.f};
static const sulfur_graphics_color caption_color = {.88f, .93f, .99f, 1.f};

static const char icon_markup[] =
    "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 96 96'>"
    "<circle cx='48' cy='48' r='44' fill='#28527a' fill-opacity='0.45'/>"
    "<circle id='icon' class='theme' cx='48' cy='48' r='33' "
    "fill='#ffb540' stroke='#ffffff' stroke-width='4'/>"
    "<polygon points='48,22 55,40 74,40 59,51 64,69 48,58 32,69 37,51 22,40 41,40' "
    "fill='#102033' fill-opacity='0.78'/>"
    "</svg>";

static const char theme_stylesheet[] = ".theme { fill: #42d6b4 !important; }";

static void base_svg_dimensions(const sulfur_svg_info *info, uint32_t *width, uint32_t *height)
{
    double w = 160.0;
    double h = 120.0;
    if (info->has_intrinsic_pixels && info->intrinsic_pixel_width >= 1.0 &&
        info->intrinsic_pixel_height >= 1.0) {
        w = info->intrinsic_pixel_width;
        h = info->intrinsic_pixel_height;
    } else if (info->has_viewbox && info->viewbox.width >= 1.0 && info->viewbox.height >= 1.0) {
        w = info->viewbox.width;
        h = info->viewbox.height;
    }
    const double max_dim = w > h ? w : h;
    if (max_dim > 320.0) {
        const double factor = 320.0 / max_dim;
        w *= factor;
        h *= factor;
    }
    *width = (uint32_t)(w < 1.0 ? 1.0 : w + 0.5);
    *height = (uint32_t)(h < 1.0 ? 1.0 : h + 0.5);
}

static sulfur_status apply_icon_stylesheet(images_svg_demo *demo, bool enabled)
{
    const char *css = enabled ? theme_stylesheet : "";
    const size_t length = enabled ? sizeof(theme_stylesheet) - 1U : 0U;
    sulfur_status status = sulfur_svg_set_stylesheet(demo->icon, css, length);
    if (status == SULFUR_STATUS_SUCCESS && demo->icon_texture != NULL) {
        status = sulfur_graphics_texture_update_from_svg(demo->icon_texture,
            (sulfur_graphics_image_region){.width = 96U, .height = 96U}, demo->icon);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        demo->applied_stylesheet = enabled;
    }
    return status;
}

static void update_svg_subtitle(images_svg_demo *demo, const char *display_name, float display_scale)
{
    snprintf(demo->subtitle, sizeof(demo->subtitle),
        "Format: SVG · %s · raster %u × %u px (%.2fx) · CSS theme %s",
        display_name, demo->artwork_width, demo->artwork_height, (double)display_scale,
        demo->applied_stylesheet ? "on" : "off");
}

sulfur_status images_svg_prepare(sulfur_graphics_context *graphics,
    const images_external_asset *external, const images_view_state *view, images_svg_demo *demo)
{
    *demo = (images_svg_demo){0};
    const char *display_name = "sample.svg";
    sulfur_status status = sulfur_svg_load_string(icon_markup, &demo->icon);

    if (status == SULFUR_STATUS_SUCCESS) {
        if (external != NULL && external->loaded && external->svg != NULL) {
            demo->artwork = external->svg;
            demo->external_svg = true;
            display_name = external->display_name;
        } else {
            char path[4096];
            images_resolve_bundled_asset("examples/format/sample.svg", path, sizeof(path));
            status = sulfur_svg_load_file(path, &demo->owned_artwork);
            demo->artwork = demo->owned_artwork;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_get_info(demo->artwork, &demo->artwork_info);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        (void)sulfur_svg_has_element(demo->artwork, "ribbon", &demo->has_ribbon);
        status = images_create_unit_quad(graphics, &demo->quad);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create_from_svg(graphics, demo->icon,
            96U, 96U, &demo->icon_texture);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = apply_icon_stylesheet(demo, view->svg_stylesheet);
    }

    uint32_t base_w = 160U;
    uint32_t base_h = 120U;
    base_svg_dimensions(&demo->artwork_info, &base_w, &base_h);

    static const double scales[IMAGES_SVG_SCALES] = {1.0, 1.5, 2.0};
    for (size_t i = 0U; i < IMAGES_SVG_SCALES && status == SULFUR_STATUS_SUCCESS; ++i) {
        demo->scale_widths[i] = (uint32_t)((double)base_w * scales[i] + 0.5);
        demo->scale_heights[i] = (uint32_t)((double)base_h * scales[i] + 0.5);
        status = sulfur_graphics_texture_create_from_svg(graphics, demo->artwork,
            demo->scale_widths[i], demo->scale_heights[i], &demo->scale_textures[i]);
    }

    const sulfur_svg *sprite_svg = demo->external_svg ? demo->artwork : demo->icon;
    demo->sprite_width = demo->external_svg ? base_w : 96U;
    demo->sprite_height = demo->external_svg ? base_h : 96U;
    const float extent = (float)(demo->sprite_width > demo->sprite_height ?
        demo->sprite_width : demo->sprite_height);
    const float errors[IMAGES_SVG_SPRITES] = {extent / 10.f, extent / 32.f, extent / 140.f};
    for (size_t i = 0U; i < IMAGES_SVG_SPRITES && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_graphics_sprite_settings settings = {
            .alpha_threshold = 24U,
            .max_error = errors[i],
            .max_vertices = 4096U,
            .edge_padding = 1.f,
        };
        uint32_t required = 0U;
        status = sulfur_graphics_sprite_geometry_create_from_svg(graphics, sprite_svg,
            demo->sprite_width, demo->sprite_height, &settings, &required, &demo->sprites[i]);
        if (status == SULFUR_STATUS_INVALID_RANGE && required > settings.max_vertices) {
            status = SULFUR_STATUS_SUCCESS;
        }
    }

    if (status == SULFUR_STATUS_SUCCESS) {
        status = images_svg_sync(graphics, NULL, demo, view);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        update_svg_subtitle(demo, display_name, view->display_scale * view->zoom_scale);
        demo->active = true;
    } else {
        (void)images_svg_destroy(demo);
    }
    return status;
}

sulfur_status images_svg_sync(sulfur_graphics_context *graphics, sulfur_pane *pane,
    images_svg_demo *demo, const images_view_state *view)
{
    uint32_t base_w = 160U;
    uint32_t base_h = 120U;
    base_svg_dimensions(&demo->artwork_info, &base_w, &base_h);

    const double effective_scale = (double)(view->display_scale > 0.f ? view->display_scale : 1.f) *
        (double)(view->zoom_scale > 0.f ? view->zoom_scale : 1.f);
    double scaled_w = (double)base_w * effective_scale;
    double scaled_h = (double)base_h * effective_scale;
    if (scaled_w < 1.0) {
        scaled_w = 1.0;
    }
    if (scaled_h < 1.0) {
        scaled_h = 1.0;
    }
    if (scaled_w > 4096.0 || scaled_h > 4096.0) {
        const double clamp = 4096.0 / (scaled_w > scaled_h ? scaled_w : scaled_h);
        scaled_w *= clamp;
        scaled_h *= clamp;
    }
    const uint32_t next_w = (uint32_t)(scaled_w + 0.5);
    const uint32_t next_h = (uint32_t)(scaled_h + 0.5);

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const bool resize_needed = demo->artwork_texture == NULL ||
        next_w != demo->artwork_width || next_h != demo->artwork_height;
    const bool theme_needed = view->svg_stylesheet != demo->applied_stylesheet;

    if ((resize_needed || theme_needed) && pane != NULL) {
        (void)sulfur_pane_invalidate(pane);
    }
    if (resize_needed) {
        sulfur_graphics_texture *next = NULL;
        status = sulfur_graphics_texture_create_from_svg(graphics, demo->artwork,
            next_w, next_h, &next);
        if (status == SULFUR_STATUS_SUCCESS) {
            if (demo->artwork_texture != NULL) {
                status = sulfur_graphics_texture_destroy(demo->artwork_texture);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                demo->artwork_texture = next;
                demo->artwork_width = next_w;
                demo->artwork_height = next_h;
            } else {
                (void)sulfur_graphics_texture_destroy(next);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && theme_needed) {
        status = apply_icon_stylesheet(demo, view->svg_stylesheet);
        if (status == SULFUR_STATUS_SUCCESS && demo->external_svg) {
            const char *css = view->svg_stylesheet ? theme_stylesheet : "";
            const size_t len = view->svg_stylesheet ? sizeof(theme_stylesheet) - 1U : 0U;
            status = sulfur_svg_set_stylesheet((sulfur_svg *)demo->artwork, css, len);
            if (status == SULFUR_STATUS_SUCCESS && demo->artwork_texture != NULL) {
                status = sulfur_graphics_texture_update_from_svg(demo->artwork_texture,
                    (sulfur_graphics_image_region){
                        .width = demo->artwork_width,
                        .height = demo->artwork_height,
                    }, demo->artwork);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && (resize_needed || theme_needed)) {
        update_svg_subtitle(demo, demo->external_svg ? "external SVG" : "sample.svg",
            (float)effective_scale);
    }
    return status;
}

sulfur_status images_svg_destroy(images_svg_demo *demo)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < IMAGES_SVG_SPRITES; ++i) {
        if (demo->sprites[i] != NULL) {
            const sulfur_status end = sulfur_graphics_sprite_geometry_destroy(demo->sprites[i]);
            demo->sprites[i] = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    for (size_t i = 0U; i < IMAGES_SVG_SCALES; ++i) {
        if (demo->scale_textures[i] != NULL) {
            const sulfur_status end = sulfur_graphics_texture_destroy(demo->scale_textures[i]);
            demo->scale_textures[i] = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    if (demo->artwork_texture != NULL) {
        const sulfur_status end = sulfur_graphics_texture_destroy(demo->artwork_texture);
        demo->artwork_texture = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (demo->icon_texture != NULL) {
        const sulfur_status end = sulfur_graphics_texture_destroy(demo->icon_texture);
        demo->icon_texture = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (demo->quad != NULL) {
        const sulfur_status end = sulfur_graphics_geometry_destroy(demo->quad);
        demo->quad = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_svg_destroy(demo->owned_artwork);
    demo->owned_artwork = NULL;
    demo->artwork = NULL;
    sulfur_svg_destroy(demo->icon);
    demo->icon = NULL;
    demo->active = false;
    return status;
}

sulfur_status images_svg_draw(sulfur_graphics_target *target, const images_svg_demo *demo,
    const images_view_state *view)
{
    static const char *const labels[9] = {
        "Direct vector artwork",
        "Display-scale texture",
        "Multi-scale raster (1x / 1.5x / 2x)",
        "Stylesheet override (.theme)",
        "Alpha over checkerboard",
        "Texture subregion & tint",
        "Stretched viewport",
        "Spatial vector texture",
        "SVG sprite silhouettes",
    };
    static const char *const scale_labels[IMAGES_SVG_SCALES] = {"1.0x", "1.5x", "2.0x"};
    static const char *const sprite_levels[IMAGES_SVG_SPRITES] = {"Coarse", "Medium", "Fine"};

    const float top = (float)IMAGES_HEADER_HEIGHT;
    const float avail_w = view->width - 40.f;
    const float avail_h = view->height - top - 16.f;
    const float gap_x = 14.f;
    const float gap_y = 10.f;
    const float card_w = (avail_w - 2.f * gap_x) / 3.f;
    const float card_h = (avail_h - 2.f * gap_y) / 3.f;

    uint32_t base_w = 160U;
    uint32_t base_h = 120U;
    base_svg_dimensions(&demo->artwork_info, &base_w, &base_h);

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < 9U && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float x = 20.f + (float)(i % 3U) * (card_w + gap_x);
        const float y = top + (float)(i / 3U) * (card_h + gap_y);
        const float inner_x = x + 12.f;
        const float inner_y = y + 32.f;
        const float inner_w = card_w - 24.f;
        const float inner_h = card_h - 42.f;
        const float cx = inner_x + inner_w * .5f;
        const float cy = inner_y + inner_h * .5f;

        status = images_draw_card_frame(target, x, y, card_w, card_h, labels[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_clip(target, inner_x, inner_y, inner_w, inner_h);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }

        const float fit = fminf(inner_w / (float)base_w, inner_h / (float)base_h);
        const float draw_w = fit * (float)base_w * view->zoom_scale;
        const float draw_h = fit * (float)base_h * view->zoom_scale;

        if (i == 0U) {
            status = sulfur_graphics_draw_svg(target, demo->artwork, NULL,
                cx - draw_w * .5f, cy - draw_h * .5f, draw_w, draw_h);
        } else if (i == 1U) {
            const float tex_h = inner_h - 18.f;
            const float tex_fit = fminf(inner_w / (float)base_w, tex_h / (float)base_h);
            status = images_draw_planar_quad(target, demo->quad, demo->artwork_texture,
                cx, inner_y + tex_h * .5f, tex_fit * (float)base_w, tex_fit * (float)base_h,
                0.f, NULL, view->filter, white_color);
            if (status == SULFUR_STATUS_SUCCESS) {
                char info[64];
                snprintf(info, sizeof(info), "Cached GPU texture: %u × %u px",
                    demo->artwork_width, demo->artwork_height);
                status = sulfur_graphics_draw_text(target, info, inner_x, inner_y + inner_h - 3.f,
                    12.f, inner_w, caption_color);
            }
        } else if (i == 2U) {
            const float slot_w = inner_w / (float)IMAGES_SVG_SCALES;
            for (size_t s = 0U; s < IMAGES_SVG_SCALES && status == SULFUR_STATUS_SUCCESS; ++s) {
                const float slot_x = inner_x + (float)s * slot_w;
                const float slot_fit = fminf((slot_w - 8.f) / (float)base_w,
                    (inner_h - 22.f) / (float)base_h) * view->zoom_scale;
                status = images_draw_planar_quad(target, demo->quad, demo->scale_textures[s],
                    slot_x + slot_w * .5f, inner_y + (inner_h - 20.f) * .5f,
                    slot_fit * (float)base_w, slot_fit * (float)base_h,
                    0.f, NULL, view->filter, white_color);
                if (status == SULFUR_STATUS_SUCCESS) {
                    char tag[32];
                    snprintf(tag, sizeof(tag), "%s (%u×%u)", scale_labels[s],
                        demo->scale_widths[s], demo->scale_heights[s]);
                    status = sulfur_graphics_draw_text(target, tag, slot_x + 2.f,
                        inner_y + inner_h - 3.f, 11.f, slot_w - 4.f, caption_color);
                }
            }
        } else if (i == 3U) {
            const float icon_size = fminf(inner_w * .52f, inner_h - 20.f) * view->zoom_scale;
            status = images_draw_planar_quad(target, demo->quad, demo->icon_texture,
                cx, inner_y + (inner_h - 18.f) * .5f, icon_size, icon_size,
                0.f, NULL, view->filter, white_color);
            if (status == SULFUR_STATUS_SUCCESS) {
                const char *note = demo->applied_stylesheet ?
                    ".theme { fill: #42d6b4 !important }" : "Authored fill (#ffb540)";
                status = sulfur_graphics_draw_text(target, note, inner_x, inner_y + inner_h - 3.f,
                    12.f, inner_w, caption_color);
            }
        } else if (i == 4U) {
            status = images_draw_checkerboard(target, inner_x, inner_y, inner_w, inner_h, 14.f);
            if (status == SULFUR_STATUS_SUCCESS) {
                if (!demo->external_svg && demo->has_ribbon) {
                    const sulfur_svg_raster_options layer = {
                        .element_id = "ribbon",
                        .element_mode = SULFUR_SVG_ELEMENT_LAYER,
                    };
                    const float rw = fit * (float)base_w * .62f;
                    const float rh = fit * (float)base_h * .62f;
                    status = sulfur_graphics_draw_svg(target, demo->artwork, &layer,
                        inner_x + 6.f, cy - rh * .5f, rw, rh);
                    if (status == SULFUR_STATUS_SUCCESS) {
                        const float badge = fminf(inner_w * .38f, inner_h * .82f);
                        status = sulfur_graphics_draw_svg(target, demo->icon, NULL,
                            inner_x + inner_w - badge - 8.f, cy - badge * .5f, badge, badge);
                    }
                } else {
                    status = sulfur_graphics_draw_svg(target, demo->artwork, NULL,
                        cx - draw_w * .5f, cy - draw_h * .5f, draw_w, draw_h);
                }
            }
        } else if (i == 5U) {
            const sulfur_graphics_image_region region = {
                .x = demo->artwork_width / 6U,
                .y = demo->artwork_height / 6U,
                .width = demo->artwork_width > 1U ? (demo->artwork_width * 2U) / 3U : 1U,
                .height = demo->artwork_height > 1U ? (demo->artwork_height * 2U) / 3U : 1U,
            };
            status = images_draw_planar_quad(target, demo->quad, demo->artwork_texture,
                cx, cy, .82f * draw_w, .82f * draw_h, -.22f, &region, view->filter,
                (sulfur_graphics_color){.82f, .96f, 1.f, .90f});
        } else if (i == 6U) {
            const sulfur_svg_raster_options stretched = {.stretch = true};
            status = sulfur_graphics_draw_svg(target, demo->artwork, &stretched,
                inner_x + 4.f, inner_y + 4.f, inner_w - 8.f, inner_h - 8.f);
        } else if (i == 7U) {
            sulfur_mat4f perspective;
            status = sulfur_transform_perspective_f32(.70f, inner_w / inner_h, .1f, 10.f, &perspective);
            const sulfur_mat4f viewport = {{
                inner_w / view->width, 0.f, 0.f, 2.f * cx / view->width - 1.f,
                0.f, inner_h / view->height, 0.f, 2.f * cy / view->height - 1.f,
                0.f, 0.f, 1.f, 0.f,
                0.f, 0.f, 0.f, 1.f,
            }};
            const sulfur_mat4f camera = sulfur_transform_translation_f32((sulfur_vec3f){0.f, 0.f, -2.f});
            const sulfur_mat4f centered = sulfur_transform_translation_f32((sulfur_vec3f){-.5f, -.5f, 0.f});
            const float qw = fit * (float)base_w;
            const float qh = fit * (float)base_h;
            const sulfur_mat4f scale = sulfur_transform_scale_f32(
                (sulfur_vec3f){qw / inner_h, -qh / inner_h, 1.f});
            const sulfur_mat4f model = sulfur_transform_compose_f32(
                sulfur_transform_rotate_y_f32(-.58f),
                sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(.22f),
                    sulfur_transform_compose_f32(scale, centered)));
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_draw_spatial_textured(target, demo->quad,
                    demo->artwork_texture, NULL, view->filter, white_color, model, camera,
                    sulfur_transform_compose_f32(viewport, perspective),
                    (sulfur_graphics_depth_state){.test = true, .write = true});
            }
        } else {
            sulfur_graphics_texture *sprite_tex = demo->external_svg ?
                demo->scale_textures[0] : demo->icon_texture;
            const float slot = inner_w / (float)IMAGES_SVG_SPRITES;
            for (size_t s = 0U; s < IMAGES_SVG_SPRITES && status == SULFUR_STATUS_SUCCESS; ++s) {
                status = images_draw_sprite_slot(target, demo->sprites[s], sprite_tex,
                    demo->sprite_width, demo->sprite_height,
                    inner_x + (float)s * slot, inner_y, slot, inner_h,
                    view->filter, view->edges, sprite_levels[s]);
            }
        }

        const sulfur_status reset = sulfur_graphics_set_clip(target, 0.f, 0.f, view->width, view->height);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = reset;
        }
    }
    return status;
}
