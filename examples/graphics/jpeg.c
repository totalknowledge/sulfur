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

enum { WIDTH = 1040, HEIGHT = 830, SAMPLES = 3 };

typedef struct jpeg_sample {
    sulfur_image_info info;
    sulfur_graphics_texture *texture;
} jpeg_sample;

typedef struct jpeg_gallery {
    jpeg_sample images[SAMPLES];
    sulfur_graphics_geometry *quad;
    sulfur_graphics_geometry *cube;
    bool bundled;
} jpeg_gallery;

static const sulfur_graphics_color white = {1, 1, 1, 1};
static const sulfur_graphics_color text_color = {.87f, .92f, .98f, 1};

static sulfur_status prepare(sulfur_graphics_context *graphics, jpeg_gallery *gallery, const char *path)
{
    const char *const samples[] = {"examples/graphics/jpeg_baseline.jpg",
        "examples/graphics/jpeg_progressive.jpeg", "examples/graphics/jpeg_grayscale.jpg"};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < (gallery->bundled ? SAMPLES : 1U) && status == SULFUR_STATUS_SUCCESS; ++i) {
        jpeg_sample *sample = &gallery->images[i];
        const char *name = gallery->bundled ? samples[i] : path;
        sulfur_image *image = NULL;
        status = sulfur_image_load_file(name, NULL, &image);
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_image_jpeg_info jpeg;
            status = sulfur_image_get_jpeg_info(image, &jpeg);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_image_get_info(image, &sample->info);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_texture_create_from_image(graphics, image, &sample->texture);
        }
        sulfur_image_destroy(image);
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "%s: %s\n", name, sulfur_status_string(status));
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const float uv[] = {0,0, 1,0, 1,1, 0,1};
    const uint32_t corners[] = {0,1,2, 0,2,3};
    const sulfur_graphics_geometry_desc quad = {.positions = uv, .position_components = 2U,
        .vertex_count = 4U, .texcoords = uv, .indices = corners, .index_count = 6U};
    status = sulfur_graphics_geometry_create(graphics, &quad, &gallery->quad);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    const sulfur_vec3f faces[] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}};
    float positions[24][3], normals[24][3], texcoords[24][2];
    uint32_t indices[36];
    for (uint32_t face = 0U; face < 6U; ++face) {
        const sulfur_vec3f n = faces[face];
        const sulfur_vec3f axis = n.y != 0.f ? (sulfur_vec3f){0,0,1} : (sulfur_vec3f){0,1,0};
        const sulfur_vec3f u = sulfur_vec3f_cross(axis, n), v = sulfur_vec3f_cross(n, u);
        for (uint32_t i = 0U; i < 4U; ++i) {
            const uint32_t vertex = 4U * face + i;
            const sulfur_vec3f p = sulfur_vec3f_add(n, sulfur_vec3f_add(
                sulfur_vec3f_scale(u, 2.f * uv[2U * i] - 1.f), sulfur_vec3f_scale(v, 2.f * uv[2U * i + 1U] - 1.f)));
            memcpy(positions[vertex], (float[]){p.x, p.y, p.z}, sizeof(positions[vertex]));
            memcpy(normals[vertex], (float[]){n.x, n.y, n.z}, sizeof(normals[vertex]));
            texcoords[vertex][0] = uv[2U * i];
            texcoords[vertex][1] = 1.f - uv[2U * i + 1U];
        }
        for (uint32_t i = 0U; i < 6U; ++i) {
            indices[6U * face + i] = 4U * face + corners[i];
        }
    }
    const sulfur_graphics_geometry_desc cube = {.positions = positions[0], .normals = normals[0],
        .position_components = 3U, .vertex_count = 24U, .texcoords = texcoords[0],
        .indices = indices, .index_count = 36U};
    return sulfur_graphics_geometry_create(graphics, &cube, &gallery->cube);
}

static sulfur_status draw_planar(sulfur_graphics_target *target, const jpeg_gallery *gallery,
    const jpeg_sample *sample, size_t card, float x, float y, float width, float height)
{
    const sulfur_graphics_image_region region = {.x = sample->info.width / 4U, .y = sample->info.height / 4U,
        .width = (sample->info.width + 1U) / 2U, .height = (sample->info.height + 1U) / 2U};
    const float source_w = (float)(card == 6U ? region.width : sample->info.width);
    const float source_h = (float)(card == 6U ? region.height : sample->info.height);
    const float fit = fminf(width / source_w, height / source_h);
    const float angle = card == 3U ? -.32f : 0.f;
    const float scale = card == 0U ? 1.f : card == 3U ? .72f * fit : fit;
    sulfur_graphics_color tint = white;
    if (card == 4U) {
        tint = (sulfur_graphics_color){.72f, .95f, .40f, 1};
    } else if (card == 5U) {
        tint.alpha = .43f;
    }
    const sulfur_mat4f center = sulfur_transform_translation_f32((sulfur_vec3f){x, y, 0});
    const sulfur_mat4f rotation = sulfur_transform_rotate_z_f32(angle);
    const sulfur_mat4f size = sulfur_transform_scale_f32((sulfur_vec3f){scale * source_w, scale * source_h, 1});
    const sulfur_mat4f origin = sulfur_transform_translation_f32((sulfur_vec3f){-.5f, -.5f, 0});
    sulfur_status status = sulfur_graphics_set_mapping(target, sulfur_transform_compose_f32(center,
        sulfur_transform_compose_f32(rotation, sulfur_transform_compose_f32(size, origin))));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, gallery->quad, sample->texture, card == 6U ? &region : NULL,
            card < 2U ? SULFUR_GRAPHICS_FILTER_NEAREST : SULFUR_GRAPHICS_FILTER_LINEAR, tint);
    }
    const sulfur_status reset = sulfur_graphics_set_mapping(target, sulfur_mat4f_identity());
    return status == SULFUR_STATUS_SUCCESS ? reset : status;
}

static sulfur_status draw_spatial(sulfur_graphics_target *target, const jpeg_gallery *gallery,
    const jpeg_sample *sample, bool lit, sulfur_mat4f viewport, float aspect, float angle)
{
    sulfur_mat4f perspective;
    sulfur_status status = sulfur_transform_perspective_f32(.72f, aspect, .1f, 20.f, &perspective);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_mat4f model = sulfur_transform_compose_f32(sulfur_transform_rotate_y_f32(angle),
        sulfur_transform_rotate_x_f32(-.36f));
    const sulfur_mat4f view = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -5.4f});
    const sulfur_mat4f projection = sulfur_transform_compose_f32(viewport, perspective);
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    if (!lit) {
        return sulfur_graphics_draw_spatial_textured(target, gallery->cube, sample->texture, NULL,
            SULFUR_GRAPHICS_FILTER_LINEAR, white, model, view, projection, depth);
    }
    sulfur_graphics_material material;
    status = sulfur_graphics_material_init(&material, SULFUR_GRAPHICS_SHADING_TRADITIONAL);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    material.diffuse_map = (sulfur_graphics_material_map){sample->texture, SULFUR_GRAPHICS_FILTER_LINEAR};
    const sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .enabled = true, .color = {1, 1, 1}, .intensity = .45f},
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true, .color = {1, .96f, .87f},
            .direction = {-.38f, -.5f, -1.f}, .intensity = .78f},
    };
    return sulfur_graphics_draw_spatial_material_lights(target, gallery->cube, &material, lights,
        sizeof(lights) / sizeof(lights[0]), model, view, projection, depth);
}

static sulfur_status draw(sulfur_graphics_target *target, const jpeg_gallery *gallery, float width, float height, float angle)
{
    const struct {
        const char *label;
        size_t sample;
    } cards[] = {{"Natural size", 0}, {"Nearest-neighbor scaling", 1}, {"Linear scaling", 1},
        {"Rotation", 0}, {"Tint", 2}, {"43% opacity", 0}, {"Texture subregion", 0},
        {"Rotating spatial texture", 1}, {"Diffuse material texture", 0}};
    const char *const names[] = {"baseline", "progressive", "grayscale"};
    sulfur_status status = sulfur_graphics_clear(target, (sulfur_graphics_color){.048f, .066f, .100f, 1});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "JPEG rendering", 20.f, 32.f, 24.f, width - 40.f, text_color);
    }
    const float card_w = (width - 64.f) / 3.f, card_h = (height - 84.f) / 3.f;
    const float inner_w = card_w - 20.f, inner_h = card_h - 43.f;
    for (size_t i = 0U; i < sizeof(cards) / sizeof(cards[0]) && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float x = 20.f + (float)(i % 3U) * (card_w + 12.f);
        const float y = 46.f + (float)(i / 3U) * (card_h + 10.f);
        const float cx = x + card_w * .5f, cy = y + 33.f + inner_h * .5f;
        const size_t sample = gallery->bundled ? cards[i].sample : 0U;
        status = sulfur_graphics_fill_rounded_rect(target, x, y, card_w, card_h, 8.f,
            (sulfur_graphics_color){.125f, .175f, .25f, 1});
        if (status == SULFUR_STATUS_SUCCESS) {
            char label[80];
            if (gallery->bundled) {
                snprintf(label, sizeof(label), "%s · %s", cards[i].label, names[sample]);
            } else {
                snprintf(label, sizeof(label), "%s", cards[i].label);
            }
            status = sulfur_graphics_draw_text(target, label, x + 10.f, y + 24.f, 15.f, inner_w, text_color);
        }
        if (status == SULFUR_STATUS_SUCCESS && i == 5U) {
            status = sulfur_graphics_fill_rect(target, x + 10.f, y + 33.f, inner_w * .5f, inner_h,
                (sulfur_graphics_color){.71f, .82f, .91f, 1});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_set_clip(target, x + 10.f, y + 33.f, inner_w, inner_h);
        }
        if (status == SULFUR_STATUS_SUCCESS && i < 7U) {
            status = draw_planar(target, gallery, &gallery->images[sample], i, cx, cy, inner_w, inner_h);
        } else if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_mat4f viewport = {{inner_w / width, 0, 0, 2.f * cx / width - 1.f,
                0, inner_h / height, 0, 2.f * cy / height - 1.f, 0, 0, 1, 0, 0, 0, 0, 1}};
            status = draw_spatial(target, gallery, &gallery->images[sample], i == 8U,
                viewport, inner_w / inner_h, i == 7U ? angle : -.56f);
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
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc && argv[i + 1][0] != '-') {
            char *end;
            errno = 0;
            const unsigned long long count = strtoull(argv[++i], &end, 10);
            if (errno != 0 || count == 0U || count > SIZE_MAX || *end != '\0') {
                fputs("Invalid frame count\n", stderr);
                return 2;
            }
            limit = (size_t)count;
        } else if (path == NULL && argv[i][0] != '-') {
            path = argv[i];
        } else {
            fputs("Usage: jpeg [FILE] [--headless] [--frames N]\n", stderr);
            return 2;
        }
    }
    const char *directory = getenv("BUILD_WORKING_DIRECTORY");
    if (path != NULL && path[0] != '/' && directory != NULL && chdir(directory) != 0) {
        perror("JPEG working directory");
        return 1;
    }
    if (headless && limit == 0U) {
        limit = 1U;
    }

    jpeg_gallery gallery = {.bundled = path == NULL};
    sulfur_window_context *windows = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *offscreen = NULL;
    sulfur_status status;
    if (headless) {
        status = sulfur_graphics_context_create(&graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_offscreen_target_create(graphics, WIDTH, HEIGHT, &offscreen);
        }
    } else {
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur JPEG Rendering";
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
        status = prepare(graphics, &gallery, path);
    }
    const struct timespec delay = {.tv_nsec = 16666667L};
    size_t frames = 0U;
    float angle = .52f;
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
            if (info.minimized || info.logical_width == 0U || info.logical_height == 0U) {
                (void)nanosleep(&delay, NULL);
                continue;
            }
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw(target, &gallery, (float)info.logical_width, (float)info.logical_height, angle);
            const sulfur_status end = headless ? sulfur_graphics_end(target) : sulfur_window_frame_end(window);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
                ++frames;
                angle = fmodf(angle + .018f, 6.2831853f);
            }
        }
        if (!headless) {
            (void)nanosleep(&delay, NULL);
        }
    }
    const sulfur_status window_end = sulfur_window_destroy_checked(window);
    sulfur_graphics_target_destroy(offscreen);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = window_end;
    }
    for (size_t i = 0U; i < SAMPLES; ++i) {
        if (gallery.images[i].texture != NULL) {
            const sulfur_status result = sulfur_graphics_texture_destroy(gallery.images[i].texture);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = result;
            }
        }
    }
    sulfur_graphics_geometry *const meshes[] = {gallery.quad, gallery.cube};
    for (size_t i = 0U; i < sizeof(meshes) / sizeof(meshes[0]); ++i) {
        if (meshes[i] != NULL) {
            const sulfur_status result = sulfur_graphics_geometry_destroy(meshes[i]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = result;
            }
        }
    }
    const sulfur_status context_end = windows != NULL ? sulfur_window_context_destroy_checked(windows) :
        graphics != NULL ? sulfur_graphics_context_destroy(graphics) : SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = context_end;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "JPEG rendering failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    printf("Rendered %zu JPEG frames %s\n", frames, headless ? "offscreen" : "on Wayland");
    return 0;
}
