#define _POSIX_C_SOURCE 200809L

#include "examples/graphics/images.h"

#include <math.h>
#include <string.h>

static const sulfur_graphics_color white_color = {1.f, 1.f, 1.f, 1.f};

sulfur_status images_png_prepare(sulfur_graphics_context *graphics, sulfur_window *window,
    const images_external_asset *external, images_demo_kind kind, images_png_demo *demo)
{
    *demo = (images_png_demo){0};
    sulfur_image *owned = NULL;
    const sulfur_image *source = NULL;
    const bool webp = kind == IMAGES_DEMO_WEBP;
    const char *display_name = webp ? "webp_sample.webp" : "png_sample.png";
    const char *format_name = webp ? "WebP" : "PNG";

    if (external != NULL && external->loaded && external->image != NULL &&
        (webp ? external->preferred_demo == IMAGES_DEMO_WEBP : external->preferred_demo != IMAGES_DEMO_WEBP)) {
        source = external->image;
        display_name = external->display_name;
        format_name = external->format_name;
    } else {
        char path[4096];
        images_resolve_bundled_asset(webp ? "examples/graphics/webp_sample.webp" :
            "examples/graphics/png_sample.png", path, sizeof(path));
        sulfur_status load = sulfur_image_load(path, NULL, &owned);
        if (load != SULFUR_STATUS_SUCCESS) {
            return load;
        }
        source = owned;
    }

    snprintf(demo->format_label, sizeof(demo->format_label), "%s", format_name);
    sulfur_status status = sulfur_image_get_information(source, &demo->image);
    if (status == SULFUR_STATUS_SUCCESS) {
        demo->has_png_info = sulfur_image_get_png_information(source, &demo->png) == SULFUR_STATUS_SUCCESS;
        status = sulfur_graphics_texture_create_from_image(graphics, source, &demo->texture);
    }
    if (status == SULFUR_STATUS_SUCCESS &&
        sulfur_image_get_animation_information(source, &demo->animation_info) == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_retain(source, &demo->animation);
        const uint32_t loops = demo->animation_info.loop_count;
        demo->clip.end = (double)demo->animation_info.duration_ms * (loops != 0 ? loops : 1U) / 1000.;
        demo->playback = (sulfur_animation_playback){.speed = 1., .loop = loops == 0};
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = images_create_unit_quad(graphics, &demo->quad);
    }
    const float extent = (float)(demo->image.width > demo->image.height ?
        demo->image.width : demo->image.height);
    const float errors[IMAGES_PNG_SPRITES] = {extent / 12.f, extent / 44.f, extent / 180.f};
    for (size_t i = 0U; i < IMAGES_PNG_SPRITES && status == SULFUR_STATUS_SUCCESS && demo->animation == NULL; ++i) {
        const sulfur_graphics_sprite_settings settings = {
            .alpha_threshold = 16U,
            .max_error = errors[i],
            .max_vertices = 8192U,
            .edge_padding = 1.f,
        };
        uint32_t required = 0U;
        status = sulfur_graphics_sprite_geometry_create_from_image(graphics, source, &settings,
            &required, &demo->sprites[i]);
        if (status == SULFUR_STATUS_INVALID_RANGE && required > settings.max_vertices) {
            status = SULFUR_STATUS_SUCCESS;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && window != NULL &&
        demo->image.width <= 256U && demo->image.height <= 256U) {
        const sulfur_status icon_status = sulfur_window_set_title_icon(window, source);
        if (icon_status != SULFUR_STATUS_UNSUPPORTED) {
            status = icon_status;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_status application_icon_status = sulfur_window_set_application_icon(window, source);
            if (application_icon_status != SULFUR_STATUS_UNSUPPORTED) {
                status = application_icon_status;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (demo->has_png_info) {
            snprintf(demo->subtitle, sizeof(demo->subtitle),
                "Format: %s · %s · %u × %u px · %u-bit%s%s",
                demo->format_label, display_name, demo->image.width, demo->image.height,
                demo->png.bit_depth,
                demo->png.alpha_channel || demo->png.transparency_chunk ? " · alpha" : "",
                demo->png.interlaced ? " · Adam7" : "");
        } else if (demo->animation != NULL) {
            snprintf(demo->subtitle, sizeof(demo->subtitle),
                "Format: %s · %s · %u × %u px · %u frames",
                demo->format_label, display_name, demo->image.width, demo->image.height,
                demo->animation_info.frame_count);
        } else {
            snprintf(demo->subtitle, sizeof(demo->subtitle),
                "Format: %s · %s · %u × %u px · RGBA8 texture & sprite meshes",
                demo->format_label, display_name, demo->image.width, demo->image.height);
        }
        demo->active = true;
    } else {
        (void)images_png_destroy(demo);
    }
    sulfur_image_destroy(owned);
    return status;
}

sulfur_status images_png_destroy(images_png_demo *demo)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < IMAGES_PNG_SPRITES; ++i) {
        if (demo->sprites[i] != NULL) {
            const sulfur_status end = sulfur_graphics_sprite_geometry_destroy(demo->sprites[i]);
            demo->sprites[i] = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    if (demo->quad != NULL) {
        const sulfur_status end = sulfur_graphics_geometry_destroy(demo->quad);
        demo->quad = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    if (demo->texture != NULL) {
        const sulfur_status end = sulfur_graphics_texture_destroy(demo->texture);
        demo->texture = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    sulfur_image_destroy(demo->animation);
    demo->animation = NULL;
    demo->active = false;
    return status;
}

sulfur_status images_png_sync(images_png_demo *demo, uint64_t now_ns)
{
    if (demo->animation == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (!demo->animation_started) {
        demo->animation_started = true;
        demo->last_tick_ns = now_ns;
        return SULFUR_STATUS_SUCCESS;
    }
    const double elapsed = now_ns >= demo->last_tick_ns ? (double)(now_ns - demo->last_tick_ns) / 1e9 : 0.;
    sulfur_animation_playback next = demo->playback;
    sulfur_status status = sulfur_animation_playback_advance(&demo->clip, elapsed, &next);
    uint32_t frame_index;
    if (status == SULFUR_STATUS_SUCCESS) {
        const uint64_t time_ms = (uint64_t)floor(next.time * 1000. + 1e-6);
        status = sulfur_image_animation_frame_at(demo->animation, time_ms, &frame_index);
    }
    if (status == SULFUR_STATUS_SUCCESS && frame_index != demo->frame_index) {
        status = sulfur_graphics_texture_update_image_frame(demo->texture, demo->animation, frame_index);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        demo->frame_index = frame_index;
        demo->last_tick_ns = now_ns;
        demo->playback = next;
    }
    return status;
}

static sulfur_status draw_png_sprites(sulfur_graphics_target *target, const images_png_demo *demo,
    const images_view_state *view, float x, float y, float width, float height)
{
    static const char *const levels[IMAGES_PNG_SPRITES] = {"Coarse", "Medium", "Fine"};
    const float slot = width / (float)IMAGES_PNG_SPRITES;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < IMAGES_PNG_SPRITES && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = images_draw_sprite_slot(target, demo->sprites[i], demo->texture,
            demo->image.width, demo->image.height, x + (float)i * slot, y, slot, height,
            view->filter, view->edges, levels[i]);
    }
    return status;
}

sulfur_status images_png_draw(sulfur_graphics_target *target, const images_png_demo *demo,
    const images_view_state *view)
{
    static const char *const labels[9] = {
        "Natural size",
        "Nearest-neighbor scaling",
        "Linear scaling",
        "Rotation",
        "Alpha over checkerboard",
        "Tint and opacity",
        "Texture subregion",
        "Spatial texture",
        "Sprite silhouettes",
    };

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < IMAGES_CARD_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_layout_rect card = view->cards[i];
        const float x = (float)card.x, y = (float)card.y;
        const float card_w = (float)card.width, card_h = (float)card.height;
        const float inner_x = x + 12.f;
        const float inner_y = y + 32.f;
        const float inner_w = card_w - 24.f;
        const float inner_h = card_h - 42.f;
        const float center_x = inner_x + inner_w * .5f;
        const float center_y = inner_y + inner_h * .5f;

        const bool animation_preview = i == 8U && demo->animation != NULL;
        status = images_draw_card_frame(target, x, y, card_w, card_h,
            animation_preview ? "Animation canvas" : labels[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_clip(target, inner_x, inner_y, inner_w, inner_h);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }

        const float fit = fminf(inner_w / (float)demo->image.width,
            inner_h / (float)demo->image.height);
        const float scaled_w = fit * (float)demo->image.width * view->zoom_scale;
        const float scaled_h = fit * (float)demo->image.height * view->zoom_scale;

        if (i == 4U) {
            status = images_draw_checkerboard(target, inner_x, inner_y, inner_w, inner_h, 14.f);
        }
        if (status == SULFUR_STATUS_SUCCESS && (i < 7U || animation_preview)) {
            const bool rotated = i == 3U;
            const sulfur_graphics_color tint = i == 5U ?
                (sulfur_graphics_color){.64f, .86f, .98f, .55f} : white_color;
            const sulfur_graphics_image_region region = {
                .x = demo->image.width / 8U,
                .y = demo->image.height / 8U,
                .width = demo->image.width > 1U ? demo->image.width / 2U : 1U,
                .height = demo->image.height > 1U ? demo->image.height / 2U : 1U,
            };
            const sulfur_graphics_filter filter = i == 1U ? SULFUR_GRAPHICS_FILTER_NEAREST :
                i == 2U ? SULFUR_GRAPHICS_FILTER_LINEAR : view->filter;
            const float draw_w = i == 0U ? (float)demo->image.width * view->zoom_scale :
                rotated ? .78f * scaled_w : scaled_w;
            const float draw_h = i == 0U ? (float)demo->image.height * view->zoom_scale :
                rotated ? .78f * scaled_h : scaled_h;
            status = images_draw_planar_quad(target, demo->quad, demo->texture,
                center_x, center_y, draw_w, draw_h, rotated ? -.32f : 0.f,
                i == 6U ? &region : NULL, filter, tint);
        } else if (status == SULFUR_STATUS_SUCCESS && i == 7U) {
            sulfur_mat4f perspective;
            status = sulfur_transform_perspective_f32(.70f, inner_w / inner_h, .1f, 10.f, &perspective);
            const sulfur_mat4f viewport = {{
                inner_w / view->width, 0.f, 0.f, 2.f * center_x / view->width - 1.f,
                0.f, inner_h / view->height, 0.f, 2.f * center_y / view->height - 1.f,
                0.f, 0.f, 1.f, 0.f,
                0.f, 0.f, 0.f, 1.f,
            }};
            const sulfur_mat4f camera = sulfur_transform_translation_f32((sulfur_vec3f){0.f, 0.f, -2.f});
            const sulfur_mat4f centered = sulfur_transform_translation_f32((sulfur_vec3f){-.5f, -.5f, 0.f});
            const float quad_w = fit * (float)demo->image.width;
            const float quad_h = fit * (float)demo->image.height;
            const sulfur_mat4f scale = sulfur_transform_scale_f32(
                (sulfur_vec3f){quad_w / inner_h, -quad_h / inner_h, 1.f});
            const sulfur_mat4f model = sulfur_transform_compose_f32(
                sulfur_transform_rotate_y_f32(.66f),
                sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(-.25f),
                    sulfur_transform_compose_f32(scale, centered)));
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_draw_spatial_textured(target, demo->quad, demo->texture,
                    NULL, view->filter, white_color, model, camera,
                    sulfur_transform_compose_f32(viewport, perspective),
                    (sulfur_graphics_depth_state){.test = true, .write = true});
            }
        } else if (status == SULFUR_STATUS_SUCCESS && i == 8U) {
            status = draw_png_sprites(target, demo, view, inner_x, inner_y, inner_w, inner_h);
        }

        const sulfur_status reset = sulfur_graphics_set_clip(target, 0.f, 0.f, view->width, view->height);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = reset;
        }
    }
    return status;
}
