#define _POSIX_C_SOURCE 200809L

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { MATERIAL_COUNT = 12, MAP_COUNT = 4, WIDTH = 1040, HEIGHT = 700 };

typedef struct gallery {
    sulfur_graphics_geometry *sphere;
    sulfur_graphics_texture *maps[MAP_COUNT];
    sulfur_graphics_material materials[MATERIAL_COUNT];
} gallery;

static sulfur_status make_sphere(sulfur_graphics_context *graphics, sulfur_graphics_geometry **sphere)
{
    enum { SIDES = 48, RINGS = 24, VERTICES = (SIDES + 1) * (RINGS + 1) };
    float positions[VERTICES][3];
    float uv[VERTICES][2];
    uint32_t indices[(RINGS - 1U) * SIDES * 6U];
    size_t count = 0U;
    for (uint32_t i = 0U; i <= RINGS; ++i) {
        float v = (float)i / RINGS;
        float theta = SULFUR_MATH_PI_F32 * v;
        for (uint32_t j = 0U; j <= SIDES; ++j) {
            float u = (float)j / SIDES;
            float phi = 2.0f * SULFUR_MATH_PI_F32 * u;
            uint32_t a = i * (SIDES + 1U) + j;
            positions[a][0] = sinf(theta) * cosf(phi);
            positions[a][1] = cosf(theta);
            positions[a][2] = sinf(theta) * sinf(phi);
            uv[a][0] = u;
            uv[a][1] = v;
            if (i == RINGS || j == SIDES) {
                continue;
            }
            uint32_t b = a + 1U, c = a + SIDES + 1U, d = c + 1U;
            if (i != 0U) {
                indices[count++] = a;
                indices[count++] = b;
                indices[count++] = c;
            }
            if (i + 1U != RINGS) {
                indices[count++] = b;
                indices[count++] = d;
                indices[count++] = c;
            }
        }
    }
    const sulfur_graphics_geometry_desc desc = {
        .positions = positions[0], .position_components = 3U, .vertex_count = VERTICES,
        .normals = positions[0], .texcoords = uv[0], .indices = indices,
        .index_count = (uint32_t)count, .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    return sulfur_graphics_geometry_create(graphics, &desc, sphere);
}

static sulfur_status make_maps(sulfur_graphics_context *graphics, gallery *demo)
{
    enum { EXTENT = 64 };
    uint8_t pixels[EXTENT][EXTENT][4];
    for (size_t map = 0U; map < MAP_COUNT; ++map) {
        for (uint32_t y = 0U; y < EXTENT; ++y) {
            for (uint32_t x = 0U; x < EXTENT; ++x) {
                bool tile = ((x / 8U + y / 8U) % 2U) != 0U;
                uint8_t *pixel = pixels[y][x];
                if (map == 0U) {
                    pixel[0] = tile ? 230U : 28U;
                    pixel[1] = tile ? 184U : 143U;
                    pixel[2] = tile ? 95U : 143U;
                } else if (map == 1U) {
                    pixel[0] = pixel[1] = pixel[2] = tile ? 255U : 0U;
                } else if (map == 2U) {
                    pixel[0] = pixel[1] = pixel[2] = tile ? 255U : 12U;
                } else {
                    pixel[0] = pixel[1] = pixel[2] = 255U;
                }
                bool hole = map == 3U && x % 8U >= 2U && y % 8U >= 2U;
                pixel[3] = hole ? 0U : 255U;
            }
        }
        sulfur_status status = sulfur_graphics_texture_create(graphics, EXTENT, EXTENT,
            pixels[0][0], &demo->maps[map]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare(sulfur_graphics_context *graphics, gallery *demo)
{
    sulfur_status status = make_sphere(graphics, &demo->sphere);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = make_maps(graphics, demo);
    }
    sulfur_graphics_material *m = demo->materials;
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < MATERIAL_COUNT; ++i) {
        status = sulfur_graphics_material_init(&m[i],
            i == 0U ? SULFUR_GRAPHICS_SHADING_UNLIT : SULFUR_GRAPHICS_SHADING_TRADITIONAL);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    m[0].diffuse = (sulfur_vec3f){.44f, .74f, .94f};
    m[1].diffuse = (sulfur_vec3f){.78f, .38f, .32f};
    m[2] = m[1];
    m[2].properties.traditional.specular = (sulfur_vec3f){.93f, .9f, .84f};
    m[2].properties.traditional.shininess = .15f;
    m[3] = m[2];
    m[3].properties.traditional.shininess = .88f;
    m[4].diffuse = (sulfur_vec3f){.27f, .38f, .68f};
    m[4].properties.traditional.specular = (sulfur_vec3f){1.f, .52f, .38f};
    m[4].properties.traditional.shininess = .28f;
    m[5].diffuse = (sulfur_vec3f){0.f, .2f, .18f};
    m[5].emissive = (sulfur_vec3f){.24f, .82f, .70f};
    m[6].diffuse_map = (sulfur_graphics_material_map){demo->maps[0], SULFUR_GRAPHICS_FILTER_LINEAR};
    m[7] = m[2];
    m[7].diffuse = (sulfur_vec3f){.32f, .43f, .60f};
    m[7].properties.traditional.specular_map =
        (sulfur_graphics_material_map){demo->maps[1], SULFUR_GRAPHICS_FILTER_NEAREST};
    m[8] = m[7];
    m[8].properties.traditional.specular_map = (sulfur_graphics_material_map){0};
    m[8].properties.traditional.shininess = .85f;
    m[8].properties.traditional.shininess_map =
        (sulfur_graphics_material_map){demo->maps[2], SULFUR_GRAPHICS_FILTER_NEAREST};
    m[9].diffuse = (sulfur_vec3f){.92f, .71f, .32f};
    m[9].diffuse_map = (sulfur_graphics_material_map){demo->maps[3], SULFUR_GRAPHICS_FILTER_NEAREST};
    m[9].coverage = SULFUR_GRAPHICS_COVERAGE_MASKED;
    m[9].double_sided = true;
    m[10].diffuse = (sulfur_vec3f){.52f, .82f, 1.f};
    m[10].properties.traditional.specular = (sulfur_vec3f){.9f, .95f, 1.f};
    m[10].coverage = SULFUR_GRAPHICS_COVERAGE_BLENDED;
    m[10].opacity = .55f;
    m[11] = m[4];
    m[11].diffuse = (sulfur_vec3f){.76f, .35f, .40f};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_card(sulfur_graphics_target *target, const gallery *demo, size_t index,
    float x, float y, float w, float h, float width, float height,
    const sulfur_graphics_directional_light *light)
{
    static const char *const titles[] = {
        "Unlit", "Matte", "Glossy plastic", "Polished highlight",
        "Colored specular", "Emissive", "Diffuse map", "Specular map",
        "Shininess map", "Alpha masked", "Alpha blended", "Overlapping surfaces",
    };
    static const char *const descriptions[] = {
        "Uniform surface color", "Diffuse reflection", "Shininess 0.15", "Shininess 0.88",
        "Warm highlight on blue", "Emission with the light off", "Two-tone surface", "Patterned highlights",
        "Broad and narrow highlights", "Cutouts reveal both sides", "55% opacity", "Opaque, masked and blended",
    };
    const sulfur_graphics_color panel = {.red = .10f, .green = .14f, .blue = .20f, .alpha = 1.f};
    const sulfur_graphics_color ink = {.red = .92f, .green = .96f, .blue = 1.f, .alpha = 1.f};
    const sulfur_graphics_color secondary = {.red = .66f, .green = .75f, .blue = .86f, .alpha = 1.f};
    sulfur_status status = sulfur_graphics_fill_rounded_rect(target, x, y, w, h, 10.f, panel);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, titles[index], x + 12.f, y + 23.f, 16.f, w - 24.f, ink);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, descriptions[index], x + 12.f, y + h - 12.f,
                                          12.f, w - 24.f, secondary);
    }
    float viewport_height = h - 55.f;
    sulfur_mat4f projection;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_perspective_f32(.63f, w / viewport_height, .1f, 30.f, &projection);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_mat4f card_to_window = {{
        w / width, 0.f, 0.f, (2.f * x + w) / width - 1.f,
        0.f, viewport_height / height, 0.f, (2.f * (y + 31.f) + viewport_height) / height - 1.f,
        0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f,
    }};
    projection = sulfur_transform_compose_f32(card_to_window, projection);
    const sulfur_mat4f view = sulfur_transform_translation_f32((sulfur_vec3f){0.f, 0.f, -4.45f});
    sulfur_graphics_depth_state depth = {
        .test = true, .write = index != 10U, .cull = SULFUR_GRAPHICS_CULL_BACK,
    };
    if (index == 9U) {
        depth.cull = SULFUR_GRAPHICS_CULL_NONE;
    }
    const sulfur_mat4f tilt = sulfur_transform_rotate_x_f32(.23f);
    if (index != 11U) {
        return sulfur_graphics_draw_spatial_material(target, demo->sphere, &demo->materials[index],
            index == 5U ? NULL : light, tilt, view, projection, depth);
    }
    const size_t layers[] = {11U, 9U, 10U};
    const sulfur_vec3f positions[] = {{-.83f, .09f, -.4f}, {0.f, .12f, .05f}, {.77f, -.15f, .5f}};
    for (size_t i = 0U; i < 3U && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_mat4f model = sulfur_transform_compose_f32(sulfur_transform_translation_f32(positions[i]),
            sulfur_transform_compose_f32(tilt, sulfur_transform_scale_uniform_f32(.76f)));
        depth.write = i != 2U;
        status = sulfur_graphics_draw_spatial_material(target, demo->sphere, &demo->materials[layers[i]],
            light, model, view, projection, depth);
    }
    return status;
}

static sulfur_status draw(sulfur_graphics_target *target, const gallery *demo,
    float width, float height, float time)
{
    const sulfur_graphics_color background = {.red = .055f, .green = .077f, .blue = .118f, .alpha = 1.f};
    const sulfur_graphics_color title = {.red = .92f, .green = .96f, .blue = 1.f, .alpha = 1.f};
    const sulfur_graphics_directional_light light = {
        .direction = {-.72f * cosf(time), -.58f, -1.f},
        .color = {1.f, .98f, .94f}, .ambient_intensity = .50f, .diffuse_intensity = .85f, .enabled = true,
    };
    sulfur_status status = sulfur_graphics_clear(target, background);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.f, width, 0.f, height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "Surface materials", 20.f, 38.f, 27.f, width - 40.f, title);
    }
    const float margin = 20.f, gap = 12.f, top = 57.f;
    const float w = (width - 2.f * margin - 3.f * gap) / 4.f;
    const float h = (height - margin - top - 2.f * gap) / 3.f;
    for (size_t i = 0U; i < MATERIAL_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = draw_card(target, demo, i, margin + (float)(i % 4U) * (w + gap),
            top + (float)(i / 4U) * (h + gap), w, h, width, height, &light);
    }
    return status;
}

static sulfur_status run(bool headless, size_t limit)
{
    gallery demo = {0};
    sulfur_window_context *windows = NULL;
    sulfur_window *window = NULL;
    sulfur_pane *pane = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_status status;
    if (headless) {
        status = sulfur_graphics_context_create(&graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_create_virtual(graphics, WIDTH, HEIGHT, &pane);
        }
    } else {
        status = sulfur_window_context_create(&windows);
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur Surface Materials";
        config.width = WIDTH;
        config.height = HEIGHT;
        config.min_width = 750U;
        config.min_height = 570U;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_create(windows, &config, &window);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_default_pane(window, &pane);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_context_get_graphics(windows, &graphics);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = prepare(graphics, &demo);
    }
    const struct timespec delay = {.tv_nsec = 16666667L};
    struct timespec started;
    if (status == SULFUR_STATUS_SUCCESS && clock_gettime(CLOCK_MONOTONIC, &started) != 0) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    size_t frames = 0U;
    while (status == SULFUR_STATUS_SUCCESS && (headless || !sulfur_window_should_close(window)) &&
           (limit == 0U || frames < limit)) {
        sulfur_window_info info = {.logical_width = WIDTH, .logical_height = HEIGHT};
        if (!headless) {
            status = sulfur_window_poll_events(windows);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_get_info(window, &info);
            }
            if (sulfur_window_should_close(window)) {
                break;
            }
            if (status == SULFUR_STATUS_SUCCESS && info.minimized) {
                (void)nanosleep(&delay, NULL);
                continue;
            }
        }
        struct timespec now;
        if (status == SULFUR_STATUS_SUCCESS && clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        float time = headless ? (float)frames * .08f :
            (float)((double)(now.tv_sec - started.tv_sec) + (double)(now.tv_nsec - started.tv_nsec) * 1.0e-9);
        sulfur_graphics_target *target = NULL;
        if (!headless) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        status = sulfur_pane_frame_begin(pane, &target);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw(target, &demo, (float)info.logical_width, (float)info.logical_height, time);
            sulfur_status end = sulfur_pane_frame_end(pane);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
        sulfur_status end = headless ? sulfur_graphics_target_wait(target) : sulfur_window_frame_end(window);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            ++frames;
        }
        if (!headless) {
            (void)nanosleep(&delay, NULL);
        }
    }
    if (headless) {
        sulfur_pane_destroy(pane);
    } else {
        sulfur_window_destroy(window);
    }
    for (size_t i = 0U; i < MAP_COUNT; ++i) {
        if (demo.maps[i] != NULL) {
            sulfur_status end = sulfur_graphics_texture_destroy(demo.maps[i]);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    if (demo.sphere != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(demo.sphere);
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
    sulfur_window_context_destroy(windows);
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("Rendered %zu surface material frames %s\n", frames, headless ? "offscreen" : "on Wayland");
    }
    return status;
}

int main(int argc, char **argv)
{
    bool headless = false;
    size_t limit = 0U;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc && argv[i + 1][0] != '-') {
            char *end = NULL;
            errno = 0;
            unsigned long long count = strtoull(argv[++i], &end, 10);
            if (count == 0U || count > SIZE_MAX || errno != 0 || *end != '\0') {
                fputs("Usage: materials [--headless] [--frames N]\n", stderr);
                return 2;
            }
            limit = (size_t)count;
        } else {
            fputs("Usage: materials [--headless] [--frames N]\n", stderr);
            return 2;
        }
    }
    sulfur_status status = run(headless, headless && limit == 0U ? 1U : limit);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Surface Materials failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
