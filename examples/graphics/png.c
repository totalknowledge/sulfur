#define _POSIX_C_SOURCE 200809L
#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { WIDTH = 1090, HEIGHT = 870, SPRITES = 3 };

typedef struct png_gallery {
    sulfur_image_info image;
    sulfur_graphics_texture *texture;
    sulfur_graphics_geometry *quad;
    sulfur_graphics_sprite_geometry *sprites[SPRITES];
    bool edges;
} png_gallery;

static const sulfur_graphics_color white = {1, 1, 1, 1};
static const sulfur_graphics_color caption = {.88f, .93f, .99f, 1};

static sulfur_status prepare(sulfur_graphics_context *graphics, const sulfur_image *image, png_gallery *gallery)
{
    sulfur_status status = sulfur_image_get_info(image, &gallery->image);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create_from_image(graphics, image, &gallery->texture);
    }
    const float positions[] = {0,0, 1,0, 1,1, 0,1};
    const uint32_t indices[] = {0,1,2, 0,2,3};
    const sulfur_graphics_geometry_desc quad = {.positions = positions, .position_components = 2,
        .vertex_count = 4, .texcoords = positions, .indices = indices, .index_count = 6};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create(graphics, &quad, &gallery->quad);
    }
    const float extent = (float)(gallery->image.width > gallery->image.height ? gallery->image.width : gallery->image.height);
    const float errors[] = {extent / 12.f, extent / 44.f, extent / 180.f};
    for (size_t i = 0; i < SPRITES && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_graphics_sprite_settings settings = {.alpha_threshold = 16U,
            .max_error = errors[i], .max_vertices = 8192U, .edge_padding = 1.f};
        uint32_t required;
        status = sulfur_graphics_sprite_geometry_create_from_image(graphics, image, &settings, &required, &gallery->sprites[i]);
        if (status == SULFUR_STATUS_INVALID_RANGE && required > settings.max_vertices) {
            status = SULFUR_STATUS_SUCCESS;
        }
    }
    return status;
}

static sulfur_status draw_planar(sulfur_graphics_target *target, const png_gallery *gallery,
    float x, float y, float w, float h, float angle, const sulfur_graphics_image_region *region,
    sulfur_graphics_filter filter, sulfur_graphics_color tint)
{
    const sulfur_mat4f origin = sulfur_transform_translation_f32((sulfur_vec3f){-.5f, -.5f, 0});
    const sulfur_mat4f size = sulfur_transform_scale_f32((sulfur_vec3f){w, h, 1});
    const sulfur_mat4f center = sulfur_transform_translation_f32((sulfur_vec3f){x, y, 0});
    const sulfur_mat4f rotation = sulfur_transform_rotate_z_f32(angle);
    sulfur_status status = sulfur_graphics_set_mapping(target, sulfur_transform_compose_f32(center,
        sulfur_transform_compose_f32(rotation, sulfur_transform_compose_f32(size, origin))));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, gallery->quad, gallery->texture, region, filter, tint);
    }
    const sulfur_status reset = sulfur_graphics_set_mapping(target, sulfur_mat4f_identity());
    return status == SULFUR_STATUS_SUCCESS ? reset : status;
}

static sulfur_status draw_sprites(sulfur_graphics_target *target, const png_gallery *gallery,
    float x, float y, float width, float height)
{
    const char *const levels[] = {"Coarse", "Medium", "Fine"};
    const float slot = width / SPRITES;
    const float scale = fminf((slot - 10.f) / gallery->image.width, (height - 24.f) / gallery->image.height);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; i < SPRITES && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float origin_x = x + (float)i * slot + .5f * (slot - scale * gallery->image.width);
        const float origin_y = y + .5f * (height - 24.f - scale * gallery->image.height);
        const sulfur_mat4f placement = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){origin_x, origin_y, 0}), sulfur_transform_scale_uniform_f32(scale));
        sulfur_graphics_geometry *geometry = NULL;
        sulfur_graphics_sprite_mesh_view mesh = {0};
        if (gallery->sprites[i] != NULL) {
            status = sulfur_graphics_sprite_geometry_get_geometry(gallery->sprites[i], &geometry);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_sprite_geometry_get_mesh(gallery->sprites[i], &mesh);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && geometry != NULL) {
            status = sulfur_graphics_set_mapping(target, placement);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_draw_textured(target, geometry, gallery->texture, NULL, SULFUR_GRAPHICS_FILTER_LINEAR, white);
            }
            const sulfur_status reset = sulfur_graphics_set_mapping(target, sulfur_mat4f_identity());
            if (status == SULFUR_STATUS_SUCCESS) {
                status = reset;
            }
        }
        if (gallery->edges && mesh.index_count <= 3000U) {
            const sulfur_graphics_color line = {.10f, .13f, .18f, .69f};
            for (uint32_t triangle = 0U; triangle < mesh.index_count && status == SULFUR_STATUS_SUCCESS; triangle += 3U) {
                for (uint32_t edge = 0U; edge < 3U && status == SULFUR_STATUS_SUCCESS; ++edge) {
                    const float *a = mesh.positions + 2U * mesh.indices[triangle + edge];
                    const float *b = mesh.positions + 2U * mesh.indices[triangle + (edge + 1U) % 3U];
                    status = sulfur_graphics_stroke_line(target, origin_x + scale * a[0], origin_y + scale * a[1],
                        origin_x + scale * b[0], origin_y + scale * b[1], .7f, line);
                }
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            char text[32];
            snprintf(text, sizeof(text), "%s · %u tris", levels[i], mesh.index_count / 3U);
            status = sulfur_graphics_draw_text(target, text, x + (float)i * slot + 3.f, y + height - 5.f,
                12.f, slot - 6.f, caption);
        }
    }
    return status;
}

static sulfur_status draw(sulfur_graphics_target *target, const png_gallery *gallery, float width, float height)
{
    const char *const labels[] = {"Natural size", "Nearest-neighbor scaling", "Linear scaling", "Rotation",
        "Alpha over checkerboard", "Tint and opacity", "Texture subregion", "Spatial texture", "Sprite silhouettes"};
    sulfur_status status = sulfur_graphics_clear(target, (sulfur_graphics_color){.055f, .073f, .106f, 1.f});
    char title[96];
    snprintf(title, sizeof(title), "PNG rendering · %u × %u pixels", gallery->image.width, gallery->image.height);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, title, 20.f, 32.f, 24.f, width - 40.f, caption);
    }
    const float card_width = (width - 70.f) / 3.f, card_height = (height - 82.f) / 3.f;
    for (size_t i = 0; i < 9U && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float x = 20.f + (float)(i % 3U) * (card_width + 15.f);
        const float y = 48.f + (float)(i / 3U) * (card_height + 10.f);
        const float inner_w = card_width - 24.f, inner_h = card_height - 44.f;
        const float center_x = x + card_width * .5f, center_y = y + 32.f + inner_h * .5f;
        status = sulfur_graphics_fill_rounded_rect(target, x, y, card_width, card_height, 8.f,
            (sulfur_graphics_color){.12f, .17f, .24f, 1.f});
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_text(target, labels[i], x + 12.f, y + 24.f, 16.f, inner_w, caption);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_clip(target, x + 12.f, y + 32.f, inner_w, inner_h);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        const float factor = fminf(inner_w / gallery->image.width, inner_h / gallery->image.height);
        const float w = factor * gallery->image.width, h = factor * gallery->image.height;
        if (i == 4U) {
            const float tile = 15.f;
            for (unsigned row = 0U; (float)row * tile < inner_h && status == SULFUR_STATUS_SUCCESS; ++row) {
                for (unsigned column = 0U; (float)column * tile < inner_w && status == SULFUR_STATUS_SUCCESS; ++column) {
                    const float shade = (row + column) % 2U == 0U ? .43f : .64f;
                    status = sulfur_graphics_fill_rect(target, x + 12.f + (float)column * tile, y + 32.f + (float)row * tile,
                        tile, tile, (sulfur_graphics_color){shade, shade, shade, 1.f});
                }
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && i < 7U) {
            const bool rotated = i == 3U;
            const sulfur_graphics_color tint = i == 5U ? (sulfur_graphics_color){.64f, .86f, .98f, .55f} : white;
            const sulfur_graphics_image_region region = {.x = gallery->image.width / 8U, .y = gallery->image.height / 8U,
                .width = gallery->image.width > 1U ? gallery->image.width / 2U : 1U,
                .height = gallery->image.height > 1U ? gallery->image.height / 2U : 1U};
            status = draw_planar(target, gallery, center_x, center_y,
                i == 0U ? (float)gallery->image.width : rotated ? .78f * w : w,
                i == 0U ? (float)gallery->image.height : rotated ? .78f * h : h, rotated ? -.32f : 0.f,
                i == 6U ? &region : NULL, i < 2U ? SULFUR_GRAPHICS_FILTER_NEAREST : SULFUR_GRAPHICS_FILTER_LINEAR, tint);
        } else if (status == SULFUR_STATUS_SUCCESS && i == 7U) {
            sulfur_mat4f perspective;
            status = sulfur_transform_perspective_f32(.70f, inner_w / inner_h, .1f, 10.f, &perspective);
            const sulfur_mat4f viewport = {{inner_w / width, 0, 0, 2.f * center_x / width - 1.f,
                0, inner_h / height, 0, 2.f * center_y / height - 1.f, 0, 0, 1, 0, 0, 0, 0, 1}};
            const sulfur_mat4f camera = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -2.f});
            const sulfur_mat4f centered = sulfur_transform_translation_f32((sulfur_vec3f){-.5f, -.5f, 0});
            const sulfur_mat4f scale = sulfur_transform_scale_f32((sulfur_vec3f){w / inner_h, -h / inner_h, 1});
            const sulfur_mat4f model = sulfur_transform_compose_f32(sulfur_transform_rotate_y_f32(.66f),
                sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(-.25f), sulfur_transform_compose_f32(scale, centered)));
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_draw_spatial_textured(target, gallery->quad, gallery->texture, NULL,
                    SULFUR_GRAPHICS_FILTER_LINEAR, white, model, camera, sulfur_transform_compose_f32(viewport, perspective),
                    (sulfur_graphics_depth_state){.test = true, .write = true});
            }
        } else if (status == SULFUR_STATUS_SUCCESS && i == 8U) {
            status = draw_sprites(target, gallery, x + 12.f, y + 32.f, inner_w, inner_h);
        }
        const sulfur_status reset = sulfur_graphics_set_clip(target, 0, 0, width, height);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = reset;
        }
    }
    return status;
}

int main(int argc, char **argv)
{
    const char *path = NULL;
    bool headless = false;
    size_t limit = 0U;
    png_gallery gallery = {0};
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--edges") == 0) {
            gallery.edges = true;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc && argv[i + 1][0] != '-') {
            char *end;
            errno = 0;
            const unsigned long long parsed = strtoull(argv[++i], &end, 10);
            if (parsed != 0U && parsed <= SIZE_MAX && *end == '\0' && errno == 0) {
                limit = (size_t)parsed;
                continue;
            }
            fputs("Invalid frame count\n", stderr);
            return 2;
        } else if (path == NULL && argv[i][0] != '-') {
            path = argv[i];
        } else {
            fputs("Usage: png [FILE] [--edges] [--headless] [--frames N]\n", stderr);
            return 2;
        }
    }
    const char *directory = getenv("BUILD_WORKING_DIRECTORY");
    if (path != NULL && path[0] != '/' && directory != NULL && chdir(directory) != 0) {
        perror("PNG working directory");
        return 1;
    }
    if (path == NULL) {
        path = "examples/graphics/png_sample.png";
    }
    if (headless && limit == 0U) {
        limit = 1U;
    }
    sulfur_image *image = NULL;
    sulfur_status status = sulfur_image_load_file(path, NULL, &image);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Could not load %s: %s\n", path, sulfur_status_string(status));
        return 1;
    }
    sulfur_window_context *windows = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *offscreen = NULL;
    if (headless) {
        status = sulfur_graphics_context_create(&graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_offscreen_target_create(graphics, WIDTH, HEIGHT, &offscreen);
        }
    } else {
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur PNG Rendering";
        config.width = WIDTH;
        config.height = HEIGHT;
        config.min_width = 680U;
        config.min_height = 520U;
        status = sulfur_window_context_create(&windows);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_create(windows, &config, &window);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_context_get_graphics(windows, &graphics);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = prepare(graphics, image, &gallery);
    }
    if (status == SULFUR_STATUS_SUCCESS && window != NULL && gallery.image.width <= 256U && gallery.image.height <= 256U) {
        const sulfur_status icon = sulfur_window_set_title_icon(window, image);
        if (icon != SULFUR_STATUS_UNSUPPORTED) {
            status = icon;
        }
    }
    sulfur_image_destroy(image);
    const struct timespec delay = {.tv_nsec = 16666667L};
    size_t frames = 0U;
    sulfur_window_info previous = {0};
    while (status == SULFUR_STATUS_SUCCESS && (limit == 0U || frames < limit)) {
        sulfur_graphics_target *target = offscreen;
        sulfur_window_info info = {.logical_width = WIDTH, .logical_height = HEIGHT};
        if (headless) {
            status = sulfur_graphics_begin(target, WIDTH, HEIGHT, 1U);
        } else {
            status = sulfur_window_poll_events(windows);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_get_info(window, &info);
            }
            if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
                break;
            }
            if (info.minimized || info.logical_width == 0U || info.logical_height == 0U ||
                (limit == 0U && frames != 0U && info.logical_width == previous.logical_width &&
                info.logical_height == previous.logical_height && info.display_scale == previous.display_scale)) {
                status = sulfur_window_wait_events(windows);
                continue;
            }
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw(target, &gallery, (float)info.logical_width, (float)info.logical_height);
            const sulfur_status end = headless ? sulfur_graphics_end(target) : sulfur_window_frame_end(window);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
                previous = info;
                ++frames;
            }
        }
        if (!headless) {
            (void)nanosleep(&delay, NULL);
        }
    }
    sulfur_status cleanup = sulfur_window_destroy_checked(window);
    sulfur_graphics_target_destroy(offscreen);
    for (size_t i = 0U; i < SPRITES; ++i) {
        if (gallery.sprites[i] != NULL) {
            const sulfur_status end = sulfur_graphics_sprite_geometry_destroy(gallery.sprites[i]);
            if (cleanup == SULFUR_STATUS_SUCCESS) {
                cleanup = end;
            }
        }
    }
    if (gallery.quad != NULL) {
        const sulfur_status end = sulfur_graphics_geometry_destroy(gallery.quad);
        if (cleanup == SULFUR_STATUS_SUCCESS) {
            cleanup = end;
        }
    }
    if (gallery.texture != NULL) {
        const sulfur_status end = sulfur_graphics_texture_destroy(gallery.texture);
        if (cleanup == SULFUR_STATUS_SUCCESS) {
            cleanup = end;
        }
    }
    const sulfur_status context_end = windows != NULL ? sulfur_window_context_destroy_checked(windows) :
        graphics != NULL ? sulfur_graphics_context_destroy(graphics) : SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = cleanup == SULFUR_STATUS_SUCCESS ? context_end : cleanup;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "PNG rendering failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    printf("Rendered %zu PNG frames %s\n", frames, headless ? "offscreen" : "on Wayland");
    return 0;
}
