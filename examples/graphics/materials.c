#define _POSIX_C_SOURCE 200809L

#include <sulfur/graphics.h>
#include <sulfur/format/model.h>
#include <sulfur/input.h>
#include <sulfur/window.h>

#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { MATERIAL_COUNT = 12, CARD_COUNT = 16, MAP_COUNT = 6, WIDTH = 1040, HEIGHT = 800 };

typedef enum lighting_demo {
    LIGHTING_DEMO_MATERIALS,
    LIGHTING_DEMO_AREA,
    LIGHTING_DEMO_ENVIRONMENT,
} lighting_demo;

typedef struct gallery {
    sulfur_graphics_geometry *sphere;
    sulfur_graphics_geometry *receiver;
    sulfur_graphics_texture *maps[MAP_COUNT];
    sulfur_graphics_target *hdr;
    sulfur_graphics_target *shadow_atlas;
    sulfur_graphics_environment *environments[4];
    sulfur_graphics_geometry *disk;
    sulfur_graphics_material materials[MATERIAL_COUNT];
} gallery;

typedef struct spotlight_controls {
    uint64_t window_id;
    float inner;
    float outer;
    float range;
    bool paused;
    bool pbr;
    bool key_only;
    float exposure;
    float yaw;
    float pitch;
    float roughness_bias;
    float metallic_bias;
    sulfur_graphics_tone_map tone_map;
    lighting_demo mode;
    unsigned selection;
    unsigned preview;
    bool background;
    bool emitters;
    bool two_sided;
    float light_x;
    float light_z;
    float angle;
    float dimension;
    float light_intensity;
    float diffuse_strength;
    float specular_strength;
} spotlight_controls;

static sulfur_event_flow spotlight_key(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    spotlight_controls *controls = user;
    if (event->window_id != controls->window_id ||
        (event->kind != SULFUR_INPUT_KEY_PRESSED && event->kind != SULFUR_INPUT_KEY_REPEATED)) {
        return SULFUR_EVENT_CONTINUE;
    }
    if (controls->mode != LIGHTING_DEMO_MATERIALS) {
        const bool pressed = event->kind == SULFUR_INPUT_KEY_PRESSED;
        switch (event->control_index) {
        case KEY_E: if (pressed) controls->selection = (controls->selection + 1U) % 4U; break;
        case KEY_V: if (pressed) controls->preview = (controls->preview + 1U) % 3U; break;
        case KEY_B: if (pressed) controls->background = !controls->background; break;
        case KEY_G: if (pressed) controls->emitters = !controls->emitters; break;
        case KEY_H: if (pressed) controls->two_sided = !controls->two_sided; break;
        case KEY_LEFT: controls->light_x = fmaxf(-2.f, controls->light_x - .12f); break;
        case KEY_RIGHT: controls->light_x = fminf(2.f, controls->light_x + .12f); break;
        case KEY_UP: controls->light_z = fminf(2.f, controls->light_z + .12f); break;
        case KEY_DOWN: controls->light_z = fmaxf(-1.1f, controls->light_z - .12f); break;
        case KEY_Q: controls->angle += .10f; break;
        case KEY_Z: controls->angle -= .10f; break;
        case KEY_I: controls->dimension = fminf(4.f, controls->dimension + .10f); break;
        case KEY_K: controls->dimension = fmaxf(.1f, controls->dimension - .10f); break;
        case KEY_PAGEUP: controls->light_intensity = fminf(8.f, controls->light_intensity + .10f); break;
        case KEY_PAGEDOWN: controls->light_intensity = fmaxf(0.f, controls->light_intensity - .10f); break;
        case KEY_1: controls->diffuse_strength = fmaxf(0.f, controls->diffuse_strength - .1f); break;
        case KEY_2: controls->diffuse_strength = fminf(4.f, controls->diffuse_strength + .1f); break;
        case KEY_3: controls->specular_strength = fmaxf(0.f, controls->specular_strength - .1f); break;
        case KEY_4: controls->specular_strength = fminf(4.f, controls->specular_strength + .1f); break;
        default: break;
        }
    }
    if (event->control_index == KEY_P && event->kind == SULFUR_INPUT_KEY_PRESSED) {
        controls->pbr = !controls->pbr;
    }
    if (controls->pbr) {
        switch (event->control_index) {
        case KEY_A: controls->yaw = remainderf(controls->yaw - .07f, 2.f * SULFUR_MATH_PI_F32); break;
        case KEY_D: controls->yaw = remainderf(controls->yaw + .07f, 2.f * SULFUR_MATH_PI_F32); break;
        case KEY_W: controls->pitch = fminf(1.3f, controls->pitch + .07f); break;
        case KEY_S: controls->pitch = fmaxf(-1.3f, controls->pitch - .07f); break;
        case KEY_R: controls->roughness_bias = fminf(1.f, controls->roughness_bias + .05f); break;
        case KEY_F: controls->roughness_bias = fmaxf(-1.f, controls->roughness_bias - .05f); break;
        case KEY_M: controls->metallic_bias = fminf(1.f, controls->metallic_bias + .05f); break;
        case KEY_N: controls->metallic_bias = fmaxf(-1.f, controls->metallic_bias - .05f); break;
        case KEY_MINUS: controls->exposure = fmaxf(-8.f, controls->exposure - .25f); break;
        case KEY_EQUAL: controls->exposure = fminf(8.f, controls->exposure + .25f); break;
        case KEY_T:
            if (event->kind == SULFUR_INPUT_KEY_PRESSED) {
                controls->tone_map = (sulfur_graphics_tone_map)((controls->tone_map + 1U) % 3U);
            }
            break;
        case KEY_L:
            if (event->kind == SULFUR_INPUT_KEY_PRESSED) {
                controls->key_only = !controls->key_only;
            }
            break;
        default: break;
        }
    }
    switch (event->control_index) {
        case KEY_DOWN: controls->inner = fmaxf(0.f, controls->inner - .035f); break;
        case KEY_UP: controls->inner = fminf(controls->outer, controls->inner + .035f); break;
        case KEY_LEFT: controls->outer = fmaxf(controls->inner, controls->outer - .035f); break;
        case KEY_RIGHT: controls->outer = fminf(1.05f, controls->outer + .035f); break;
        case KEY_LEFTBRACE: controls->range = fmaxf(1.f, controls->range - .15f); break;
        case KEY_RIGHTBRACE: controls->range = fminf(5.f, controls->range + .15f); break;
        case KEY_SPACE:
            if (event->kind == SULFUR_INPUT_KEY_PRESSED) {
                controls->paused = !controls->paused;
            }
            break;
        default: break;
    }
    return SULFUR_EVENT_CONTINUE;
}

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
                } else if (map == 4U) {
                    pixel[0] = tile ? 255U : 52U;
                    pixel[1] = tile ? 74U : 178U;
                    pixel[2] = tile ? 245U : 25U;
                } else if (map == 5U) {
                    pixel[0] = (uint8_t)(128.f + 90.f * sinf((float)x * .785f));
                    pixel[1] = (uint8_t)(128.f + 55.f * sinf((float)y * .785f));
                    pixel[2] = 235U;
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
        const float positions[] = {-2, -1, 2, -1, 2, 1, -2, 1};
        const float normals[] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
        const float uv[] = {0, 0, 1, 0, 1, 1, 0, 1};
        const uint32_t indices[] = {0, 1, 2, 0, 2, 3};
        const sulfur_graphics_geometry_desc desc = {
            .positions = positions, .position_components = 2, .vertex_count = 4,
            .normals = normals, .texcoords = uv, .indices = indices, .index_count = 6,
            .topology = SULFUR_GRAPHICS_TRIANGLES,
        };
        status = sulfur_graphics_geometry_create(graphics, &desc, &demo->receiver);
    }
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

static sulfur_status draw_spot_card(sulfur_graphics_target *target, const gallery *demo, size_t index,
    sulfur_mat4f view, sulfur_mat4f projection, sulfur_graphics_depth_state depth,
    const spotlight_controls *controls, float time, float aspect)
{
    const sulfur_graphics_light stationary = {
        .type = SULFUR_GRAPHICS_LIGHT_SPOT, .enabled = true, .color = {1.f, .58f, .33f},
        .intensity = 2.2f, .position = {index == 12U ? 0.f : -.45f, .12f, 1.9f},
        .direction = {.09f, -.02f, -1.f}, .range = controls->range, .minimum_distance = .65f,
        .inner_cone = controls->outer, .outer_cone = controls->outer,
    };
    const sulfur_graphics_light moving = {
        .type = SULFUR_GRAPHICS_LIGHT_SPOT, .enabled = true, .color = {.29f, .66f, 1.f},
        .intensity = 3.4f, .position = {.63f * sinf(time), .17f, 2.15f + .35f * cosf(time)},
        .direction = {.19f * cosf(time), -.12f, -1.f}, .range = controls->range, .minimum_distance = .75f,
        .inner_cone = controls->inner, .outer_cone = controls->outer,
    };
    sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .enabled = true, .color = {1, 1, 1}, .intensity = .55f},
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = index == 14U,
         .color = {.52f, .62f, 1.f}, .direction = {-.4f, -.5f, -1.f}, .intensity = .16f},
        {.type = SULFUR_GRAPHICS_LIGHT_POINT, .enabled = index == 14U,
         .color = {.36f, .9f, .55f}, .position = {1.1f, -.3f, 1.1f}, .intensity = .36f},
        stationary,
        moving,
    };
    lights[3].enabled = index != 13U;
    lights[4].enabled = index != 12U;
    sulfur_graphics_material material = demo->materials[index == 14U ? 6U : 1U];
    if (index != 14U) {
        material.diffuse = (sulfur_vec3f){.8f, .8f, .8f};
    }
    if (index == 15U) {
        material.properties.traditional.specular = (sulfur_vec3f){1, 1, 1};
        material.properties.traditional.shininess = .65f;
    }
    const sulfur_mat4f model = index == 15U ? sulfur_mat4f_identity() :
        sulfur_transform_scale_f32((sulfur_vec3f){.5f * aspect, 1.f, 1.f});
    return sulfur_graphics_draw_spatial_material_lights(target,
        index == 15U ? demo->sphere : demo->receiver, &material,
        lights, sizeof(lights) / sizeof(lights[0]), model, view, projection, depth);
}

static sulfur_status draw_card(sulfur_graphics_target *target, const gallery *demo, size_t index,
    float x, float y, float w, float h, float width, float height,
    const sulfur_graphics_directional_light *light, const spotlight_controls *controls, float time)
{
    static const char *const titles[] = {
        "Unlit", "Matte", "Glossy plastic", "Polished highlight",
        "Colored specular", "Emissive", "Diffuse map", "Specular map",
        "Shininess map", "Alpha masked", "Alpha blended", "Overlapping surfaces",
        "Hard spotlight", "Soft spotlight", "Overlapping spots", "Spotlight highlights",
    };
    static const char *const descriptions[] = {
        "Uniform surface color", "Diffuse reflection", "Shininess 0.15", "Shininess 0.88",
        "Warm highlight on blue", "Emission with the light off", "Two-tone surface", "Patterned highlights",
        "Broad and narrow highlights", "Cutouts reveal both sides", "55% opacity", "Opaque, masked and blended",
        "Stationary beam", "Moving beam with falloff", "Colored beams on a texture", "Diffuse and specular reflection",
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
    float aspect = w / viewport_height;
    sulfur_mat4f projection;
    if (status == SULFUR_STATUS_SUCCESS) {
        if (index >= MATERIAL_COUNT && index != 15U) {
            status = sulfur_transform_orthographic_f32(-aspect, aspect, -1.f, 1.f, .1f, 30.f, &projection);
        } else {
            status = sulfur_transform_perspective_f32(.63f, aspect, .1f, 30.f, &projection);
        }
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
    if (index >= MATERIAL_COUNT) {
        return draw_spot_card(target, demo, index, view, projection, depth, controls, time, aspect);
    }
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
    float width, float height, float time, const spotlight_controls *controls)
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
    if (status == SULFUR_STATUS_SUCCESS) {
        char settings[160];
        snprintf(settings, sizeof(settings),
            "Inner %.0f°  Outer %.0f°  Range %.2f    Up/Down Inner  Left/Right Outer  [ ] Range  Space %s",
            controls->inner * 180.f / SULFUR_MATH_PI_F32, controls->outer * 180.f / SULFUR_MATH_PI_F32,
            controls->range, controls->paused ? "Resume" : "Pause");
        status = sulfur_graphics_draw_text(target, settings, 20.f, 63.f, 15.f, width - 40.f, title);
    }
    const float margin = 20.f, gap = 12.f, top = 78.f;
    const float w = (width - 2.f * margin - 3.f * gap) / 4.f;
    const float h = (height - margin - top - 3.f * gap) / 4.f;
    for (size_t i = 0U; i < CARD_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = draw_card(target, demo, i, margin + (float)(i % 4U) * (w + gap),
            top + (float)(i / 4U) * (h + gap), w, h, width, height, &light, controls, time);
    }
    return status;
}

static sulfur_status draw_pbr_card(sulfur_graphics_target *target, const gallery *demo,
    const spotlight_controls *controls, const sulfur_graphics_lighting *lighting, size_t index,
    float x, float y, float w, float h)
{
    const sulfur_graphics_color panel = {.red = .14f, .green = .18f, .blue = .24f, .alpha = 1.f};
    sulfur_status status = sulfur_graphics_fill_rounded_rect(target, x, y, w, h, 9.f, panel);
    sulfur_mat4f projection;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_perspective_f32(.62f, w / (h - 27.f), .1f, 30.f, &projection);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_mat4f card_to_window = {{
        w / WIDTH, 0.f, 0.f, (2.f * x + w) / WIDTH - 1.f,
        0.f, (h - 27.f) / HEIGHT, 0.f, (2.f * y + h + 24.f) / HEIGHT - 1.f,
        0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f,
    }};
    projection = sulfur_transform_compose_f32(card_to_window, projection);
    const sulfur_mat4f view = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -4.35f}),
        sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(controls->pitch),
            sulfur_transform_rotate_y_f32(controls->yaw)));
    sulfur_graphics_depth_state depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK};
    const sulfur_mat4f model = sulfur_transform_rotate_x_f32(.2f);
    if (index == 12U || index == 13U) {
        return sulfur_graphics_draw_spatial_material_lights(target, demo->sphere,
            &demo->materials[index == 12U ? 2U : 0U], lighting->lights, lighting->light_count,
            model, view, projection, depth);
    }
    sulfur_graphics_lit_material material;
    status = sulfur_graphics_lit_material_init(&material, SULFUR_GRAPHICS_SHADING_PBR);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_vec3f colors[] = {{.66f, .84f, 1.f}, {.97f, .65f, .35f}, {.81f, .38f, .56f}};
    const size_t column = index % 4U, row = index / 4U;
    material.surface.diffuse = colors[row % 3U];
    material.metallic = fminf(1.f, fmaxf(0.f, .5f * (float)column + controls->metallic_bias));
    material.roughness = fminf(1.f, fmaxf(.045f, .17f + .33f * (float)row + controls->roughness_bias));
    if (index == 3U || index == 7U) {
        sulfur_graphics_material_map packed = {demo->maps[4], SULFUR_GRAPHICS_FILTER_NEAREST};
        material.surface.diffuse_map = (sulfur_graphics_material_map){demo->maps[0], SULFUR_GRAPHICS_FILTER_LINEAR};
        material.metallic_map = material.roughness_map = material.occlusion_map = packed;
        material.metallic_channel = SULFUR_GRAPHICS_OPACITY_BLUE;
        material.roughness_channel = SULFUR_GRAPHICS_OPACITY_GREEN;
        material.metallic = material.roughness = 1.f;
        if (index == 7U) {
            material.normal_map = (sulfur_graphics_material_map){demo->maps[5], SULFUR_GRAPHICS_FILTER_LINEAR};
            material.normal_sampling = (sulfur_graphics_map_sampling){.transform = true, .repeat = true, .scale = {2, 2}};
        }
    } else if (index == 11U) {
        material.surface.emissive = (sulfur_vec3f){.16f, .73f, .95f};
        material.surface.emissive_map = (sulfur_graphics_material_map){demo->maps[2], SULFUR_GRAPHICS_FILTER_LINEAR};
        material.emissive_intensity = 3.f;
    } else if (index == 14U) {
        material.surface.double_sided = true;
        depth.cull = SULFUR_GRAPHICS_CULL_NONE;
        material.surface.coverage = SULFUR_GRAPHICS_COVERAGE_MASKED;
        material.surface.opacity_map = (sulfur_graphics_material_map){demo->maps[3], SULFUR_GRAPHICS_FILTER_NEAREST};
        material.surface.opacity_channel = SULFUR_GRAPHICS_OPACITY_ALPHA;
    } else if (index == 15U) {
        sulfur_mat4f back = sulfur_transform_compose_f32(
            sulfur_transform_translation_f32((sulfur_vec3f){-.42f, .12f, -.6f}),
            sulfur_transform_scale_uniform_f32(.75f));
        material.surface.emissive = (sulfur_vec3f){.87f, .33f, .16f};
        material.emissive_intensity = 2.f;
        status = sulfur_graphics_draw_spatial_lit(target, demo->sphere, &material, lighting, back, view, projection, depth);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        material.surface.emissive = (sulfur_vec3f){0};
        material.surface.diffuse = (sulfur_vec3f){.48f, .84f, .96f};
        material.surface.opacity = .5f;
        material.surface.coverage = SULFUR_GRAPHICS_COVERAGE_BLENDED;
        depth.write = false;
    }
    return sulfur_graphics_draw_spatial_lit(target, demo->sphere, &material, lighting, model, view, projection, depth);
}

static sulfur_status render_pbr(gallery *demo, const spotlight_controls *controls, float time)
{
    const sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true, .color = {1, .94f, .86f},
         .direction = {-.9f * cosf(time), -.65f, -1.f}, .intensity = 2.5f},
        {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .enabled = !controls->key_only,
         .color = {.63f, .72f, 1}, .intensity = .32f},
        {.type = SULFUR_GRAPHICS_LIGHT_POINT, .enabled = !controls->key_only,
         .color = {.47f, .74f, 1}, .position = {1.4f, .8f * sinf(time), 1.7f}, .intensity = 3.f},
        {.type = SULFUR_GRAPHICS_LIGHT_SPOT, .enabled = !controls->key_only, .color = {1, .44f, .55f},
         .position = {-.7f, .9f * cosf(time), 2.2f}, .direction = {.2f, -.2f, -1.f},
         .inner_cone = .25f, .outer_cone = .72f, .range = 4.f, .intensity = 5.f},
    };
    const sulfur_graphics_lighting lighting = {.lights = lights, .light_count = sizeof(lights) / sizeof(lights[0])};
    sulfur_status status = sulfur_graphics_begin(demo->hdr, WIDTH, HEIGHT, 1);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_clear(demo->hdr, (sulfur_graphics_color){.08f, .105f, .15f, 1.f});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(demo->hdr, 0.f, WIDTH, 0.f, HEIGHT);
    }
    const float w = (WIDTH - 76.f) / 4.f, h = (HEIGHT - 140.f) / 4.f;
    for (size_t i = 0; i < CARD_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = draw_pbr_card(demo->hdr, demo, controls, &lighting, i,
            20.f + (float)(i % 4U) * (w + 12.f), 84.f + (float)(i / 4U) * (h + 12.f), w, h);
    }
    sulfur_status end = sulfur_graphics_end(demo->hdr);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status show_pbr(sulfur_graphics_target *target, const gallery *demo, float width, float height,
    const spotlight_controls *controls)
{
    const sulfur_graphics_color ink = {.red = .92f, .green = .96f, .blue = 1.f, .alpha = 1.f};
    sulfur_graphics_texture *image = NULL;
    sulfur_status status = sulfur_graphics_target_get_texture(demo->hdr, &image);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.f, width, 0.f, height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_tone_mapped(target, 0.f, 0.f, width, height, image,
            SULFUR_GRAPHICS_FILTER_LINEAR, controls->exposure, controls->tone_map);
    }
    const char *const tones[] = {"None", "Reinhard", "ACES"};
    char settings[240];
    snprintf(settings, sizeof(settings), "Exposure %+.2f EV   %s   %s   Space Pause   P Traditional and spotlights",
        controls->exposure, tones[controls->tone_map], controls->key_only ? "Key light" : "All lights");
    const float sx = width / WIDTH, sy = height / HEIGHT;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "Metallic–roughness materials", 20.f * sx, 30.f * sy,
            24.f * sy, width - 40.f * sx, ink);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, settings, 20.f * sx, 53.f * sy, 15.f * sy, width - 40.f * sx, ink);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "WASD Orbit   R/F Roughness   M/N Metallic   L Lights   -/= Exposure   T Tone map",
            20.f * sx, 73.f * sy, 14.f * sy, width - 40.f * sx, ink);
    }
    const char *const labels[CARD_COUNT] = {
        NULL, NULL, NULL, "Packed metallic / roughness / AO",
        NULL, NULL, NULL, "Packed maps and normal map",
        NULL, NULL, NULL, "HDR emission",
        "Traditional", "Unlit", "Alpha masked", "HDR alpha blended",
    };
    const float w = (WIDTH - 76.f) / 4.f, h = (HEIGHT - 140.f) / 4.f;
    for (size_t i = 0; i < CARD_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        char factors[64];
        const char *label = labels[i];
        if (label == NULL) {
            snprintf(factors, sizeof(factors), "Metallic %.2f   Roughness %.2f",
                fminf(1.f, fmaxf(0.f, .5f * (float)(i % 4U) + controls->metallic_bias)),
                fminf(1.f, fmaxf(.045f, .17f + .33f * (float)(i / 4U) + controls->roughness_bias)));
            label = factors;
        }
        status = sulfur_graphics_draw_text(target, label, (31.f + (float)(i % 4U) * (w + 12.f)) * sx,
            (104.f + (float)(i / 4U) * (h + 12.f)) * sy, 14.f * sy, (w - 22.f) * sx, ink);
    }
    return status;
}

static sulfur_status prepare_lighting_demo(sulfur_graphics_context *graphics, gallery *demo,
    lighting_demo mode, const char *panorama)
{
    if (mode == LIGHTING_DEMO_AREA) {
        sulfur_primitive_mesh *disk = NULL;
        const sulfur_primitive_disk_desc desc = {.outer_radius = 1.f, .radial_segments = 1U,
            .angular_segments = 32U, .end_angle = 2.0 * SULFUR_MATH_PI_F32};
        sulfur_status status = sulfur_primitive_disk(&desc, NULL, &disk);
        if (status == SULFUR_STATUS_SUCCESS) {
            const sulfur_graphics_geometry_desc geometry = {.positions = (const float *)disk->positions,
                .position_components = 3U, .vertex_count = disk->asset.vertex_count, .indices = disk->indices,
                .index_count = disk->asset.index_count, .normals = (const float *)disk->normals,
                .texcoords = (const float *)disk->texcoords};
            status = sulfur_graphics_geometry_create(graphics, &geometry, &demo->disk);
        }
        sulfur_primitive_mesh_destroy(disk);
        return status;
    }
    if (mode != LIGHTING_DEMO_ENVIRONMENT) return SULFUR_STATUS_SUCCESS;
    static const char header[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4 +X 8\n";
    unsigned char data[sizeof(header) - 1U + 4U * 4U * 8U];
    memcpy(data, header, sizeof(header) - 1U);
    for (unsigned y = 0U; y < 4U; ++y) {
        for (unsigned x = 0U; x < 8U; ++x) {
            unsigned char *p = data + sizeof(header) - 1U + 4U * (y * 8U + x);
            p[0] = (unsigned char)(94U + 9U*x);
            p[1] = (unsigned char)(131U - 21U*y);
            p[2] = (unsigned char)(228U - 48U*y);
            p[3] = x == 5U && y == 1U ? 134U : 127U;
        }
    }
    sulfur_image *image = NULL;
    sulfur_status status = panorama != NULL ? sulfur_image_load_file(panorama, NULL, &image) :
        sulfur_image_decode_memory(data, sizeof(data), 0U, 0U, &image);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const float cube[][4] = {
        {4,1,.55f,1},{.18f,.035f,.035f,1},{.8f,1.7f,3,1},
        {.10f,.06f,.025f,1},{.2f,2.0f,.78f,1},{.23f,.15f,.66f,1},
    };
    const sulfur_graphics_environment_source sources[] = {
        {.color = {.72f,.83f,1.f}},
        {.type = SULFUR_GRAPHICS_ENVIRONMENT_PROCEDURAL, .color = {.30f,.75f,1.6f},
         .ground = {.24f,.09f,.035f}, .sun_color = {18.f,12.f,4.f},
         .sun_direction = {.5f,.7f,.25f}, .sun_exponent = 420.f},
        {.type = SULFUR_GRAPHICS_ENVIRONMENT_PANORAMA, .image = image},
        {.type = SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP, .encoding = SULFUR_GRAPHICS_ENVIRONMENT_RGBA32F_LINEAR,
         .pixels = cube, .byte_count = sizeof(cube), .width = 1U, .height = 1U},
    };
    const sulfur_graphics_environment_quality quality = {.face_size = 128U, .diffuse_size = 16U,
        .diffuse_samples = 128U, .specular_samples = 128U};
    for (size_t i = 0U; i < 4U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_graphics_environment_create(graphics, &sources[i], &quality, &demo->environments[i]);
    }
    sulfur_image_destroy(image);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_shadow_atlas_create(graphics, 512, 512, 0, &demo->shadow_atlas);
    }
    return status;
}

static sulfur_status draw_area_demo(sulfur_graphics_target *target, const gallery *demo,
    float width, float height, const spotlight_controls *controls, float time)
{
    const sulfur_graphics_color white = {1,1,1,1}, panel = {.13f,.16f,.22f,1};
    const char *const names[] = {"Point", "Rectangle", "Disk", "Sphere"};
    const uint32_t quality[] = {4U,16U,64U,256U};
    const float w = (width - 60.f) / 4.f, h = (height - 115.f) / 2.f;
    sulfur_status status = sulfur_graphics_clear(target, (sulfur_graphics_color){.06f,.08f,.12f,1});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_set_orthographic(target, 0.f,width,0.f,height);
    char info[240];
    snprintf(info, sizeof(info), "Area lighting   %u samples   Size %.1f   Radiance %.1f   %s",
        quality[controls->selection], controls->dimension, controls->light_intensity,
        controls->two_sided ? "Two-sided" : "One-sided");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_draw_text(target, info, 16,29,24,width-32,white);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_draw_text(target,
        "Arrows Move   Q/Z Rotate   I/K Resize   PgUp/PgDn Radiance   E Samples   H Sides   G Emitters   Space Pause",
        16,54,15,width-32,white);
    const sulfur_mat4f view = sulfur_transform_translation_f32((sulfur_vec3f){0,0,-4.9f});
    const sulfur_graphics_depth_state depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK};
    for (unsigned i = 0U; i < 8U && status == SULFUR_STATUS_SUCCESS; ++i) {
        const unsigned shape = i % 4U;
        const float x = 15.f + shape * (w+10.f), y = 72.f + (i/4U) * (h + 10.f);
        status = sulfur_graphics_fill_rounded_rect(target,x,y,w,h,10,panel);
        if (status != SULFUR_STATUS_SUCCESS) break;
        const char *kind = i < 4U ? (shape == 0U ? "Lambert" : "Traditional") :
            (shape < 2U ? "Smooth metal" : "Rough dielectric");
        snprintf(info,sizeof(info),"%s / %s",names[shape],kind);
        status = sulfur_graphics_draw_text(target,info,x+11,y+25,17,w-22,white);
        sulfur_mat4f projection;
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_perspective_f32(.64f, w/(h-38.f), .1f, 35.f, &projection);
        if (status != SULFUR_STATUS_SUCCESS) break;
        const sulfur_mat4f viewport = {{w/width,0,0,(2*x+w)/width-1,
            0,(h-38)/height,0,(2*y+h+28)/height-1, 0,0,1,0, 0,0,0,1}};
        projection = sulfur_transform_compose_f32(viewport,projection);
        const float theta = controls->angle + .57f*sinf(time*.8f);
        const sulfur_vec3f center = {-.36f + .52f*sinf(time) + controls->light_x, .18f, 2.3f + controls->light_z};
        sulfur_graphics_light lights[] = {
            {.type = shape == 0U ? SULFUR_GRAPHICS_LIGHT_POINT : SULFUR_GRAPHICS_LIGHT_AREA,
             .area_shape = shape == 0U ? SULFUR_GRAPHICS_AREA_RECTANGLE : (sulfur_graphics_area_shape)(shape-1U),
             .position = center,.direction={-sinf(theta),0,-cosf(theta)},.up={0,1,0},.color={1,.74f,.40f},.enabled=true,
             .intensity = 4.2f*controls->light_intensity, .width=controls->dimension,
             .height=.58f*controls->dimension,.radius=.48f*controls->dimension,
             .area_samples=quality[controls->selection],.area_double_sided=controls->two_sided},
            {.type=SULFUR_GRAPHICS_LIGHT_AREA,.area_shape=SULFUR_GRAPHICS_AREA_DISK,.enabled=shape == 3U,
             .position={.92f,-.52f,1.90f},.direction={-.3f,.3f,-1},.up={0,1,0},.color={.18f,.55f,1},
             .intensity=2.f*controls->light_intensity,.radius=.30f,.area_samples=quality[controls->selection]},
        };
        sulfur_graphics_lit_material material;
        status = sulfur_graphics_lit_material_init(&material, i < 4U ?
            (shape == 0U ? SULFUR_GRAPHICS_SHADING_LAMBERT : SULFUR_GRAPHICS_SHADING_TRADITIONAL) : SULFUR_GRAPHICS_SHADING_PBR);
        if (status != SULFUR_STATUS_SUCCESS) break;
        material.surface.diffuse = (sulfur_vec3f){.81f,.84f,.86f};
        if (i < 4U && shape != 0U) {
            material.surface.properties.traditional.specular = (sulfur_vec3f){.8f,.8f,.8f};
            material.surface.properties.traditional.shininess = .82f;
        }
        material.roughness = fminf(1.f,fmaxf(.045f,(shape < 2U ? .16f : .62f)+controls->roughness_bias));
        material.metallic = fminf(1.f,fmaxf(0.f,(shape < 2U ? 1.f : 0.f)+controls->metallic_bias));
        const sulfur_graphics_lighting lighting = {.lights = lights,.light_count = 2U,
            .exposure_ev = controls->exposure, .tone_map = controls->tone_map};
        status = sulfur_graphics_set_clip(target,x,y+29.f,w,h-39.f);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_draw_spatial_lit(target,demo->sphere,&material,&lighting,
            sulfur_mat4f_identity(),view,projection,depth);
        if (status == SULFUR_STATUS_SUCCESS && controls->emitters) {
            sulfur_graphics_geometry *geometry = shape == 2U ? demo->disk : shape == 1U ? demo->receiver : demo->sphere;
            const float scale = shape == 0U ? .08f : lights[0].radius;
            const sulfur_vec3f dimensions = shape == 1U ?
                (sulfur_vec3f){lights[0].width*.25f,lights[0].height*.5f,1.f} : (sulfur_vec3f){scale,scale,scale};
            sulfur_mat4f transform = sulfur_transform_scale_f32(dimensions);
            if (shape == 2U) transform = sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(.5f*SULFUR_MATH_PI_F32),transform);
            transform = sulfur_transform_compose_f32(sulfur_transform_rotate_y_f32(theta),transform);
            transform = sulfur_transform_compose_f32(sulfur_transform_translation_f32(center),transform);
            status = sulfur_graphics_draw_spatial(target,geometry,(sulfur_graphics_color){1,.75f,.38f,1},
                transform,view,projection,(sulfur_graphics_depth_state){.test=true});
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_set_clip(target,0,0,width,height);
    }
    return status;
}

static sulfur_status draw_environment_demo(sulfur_graphics_target *target, const gallery *demo,
    float width, float height, const spotlight_controls *controls)
{
    const sulfur_graphics_color white = {1,1,1,1};
    const sulfur_mat4f view = sulfur_transform_translation_f32((sulfur_vec3f){0,0,-8.0f});
    sulfur_mat4f projection;
    sulfur_status status = sulfur_transform_perspective_f32(.84f,width/height,.1f,35.f,&projection);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_graphics_environment_settings settings = sulfur_graphics_environment_default_settings();
    const float angle = controls->angle, c = cosf(angle), s = sinf(angle);
    settings.orientation = (sulfur_mat3f){{c,0,-s, 0,1,0, s,0,c}};
    settings.diffuse_intensity = controls->diffuse_strength;
    settings.specular_intensity = controls->specular_strength;
    settings.intensity = controls->light_intensity;
    settings.background_intensity = .43f;
    settings.background_visible = controls->background;
    settings.background_map = (sulfur_graphics_environment_background)controls->preview;
    settings.background_roughness = fminf(1.f,fmaxf(.045f,.42f+controls->roughness_bias));
    sulfur_graphics_environment *environment = demo->environments[controls->selection];
    status = sulfur_graphics_clear(target, (sulfur_graphics_color){.08f,.10f,.16f,1});
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_draw_environment(target,environment,&settings,
        view,projection,controls->exposure,controls->tone_map);
    if (status != SULFUR_STATUS_SUCCESS) return status;

    sulfur_mat4f models[8];
    sulfur_graphics_shadow_caster casters[8];
    for (unsigned i = 0U; i < 8U; ++i) {
        models[i] = sulfur_transform_compose_f32(sulfur_transform_translation_f32(
            (sulfur_vec3f){((float)(i%4U)-1.5f)*1.84f, (i < 4U ? .92f : -.95f), 0.f}),
            sulfur_transform_scale_uniform_f32(.72f));
        casters[i] = (sulfur_graphics_shadow_caster){.geometry = demo->sphere, .model = models[i]};
    }
    sulfur_graphics_light direct = {.type = SULFUR_GRAPHICS_LIGHT_SPOT, .enabled = !controls->key_only,
        .color = {1,.86f,.75f}, .intensity = 65.f, .position = {1.45f,2.85f,4.2f}, .direction = {-.22f,-.46f,-1},
        .inner_cone = .31f, .outer_cone = .82f, .range = 18.f, .shadow_near = .2f, .shadow_resolution = 512U,
        .shadow_intensity = 1.f, .shadow_depth_bias = .002f, .shadow_view_count = 1U,
        .shadow_update = SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED};
    sulfur_graphics_lighting lighting = {.lights = &direct, .light_count = 1U, .environment_map = environment,
        .environment_settings = &settings, .exposure_ev = controls->exposure, .tone_map = controls->tone_map};
    sulfur_graphics_shadow_view shadow = {0};
    if (direct.enabled) {
        status = sulfur_graphics_shadow_views(&direct,NULL,NULL,&shadow,1U);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_shadow_pack(512,512,&shadow,1U);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_shadow_render(demo->shadow_atlas,&shadow,1U,casters,8U);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_target_get_texture(demo->shadow_atlas,&lighting.shadow_atlas);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        lighting.shadow_views = &shadow;
        lighting.shadow_view_count = 1U;
    }
    const sulfur_graphics_depth_state depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK};
    sulfur_graphics_lit_material material;
    status = sulfur_graphics_lit_material_init(&material,SULFUR_GRAPHICS_SHADING_LAMBERT);
    material.surface.diffuse = (sulfur_vec3f){.40f,.40f,.44f};
    const sulfur_mat4f receiver = sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){0,0,-1.1f}),
        sulfur_transform_scale_f32((sulfur_vec3f){2.24f,1.45f,1}));
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_draw_spatial_lit(target,demo->receiver,&material,&lighting,
        receiver,view,projection,(sulfur_graphics_depth_state){.test=true,.write=true});
    for (unsigned i = 0U; i < 8U && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_graphics_lit_material_init(&material,i == 7U ? SULFUR_GRAPHICS_SHADING_TRADITIONAL : SULFUR_GRAPHICS_SHADING_PBR);
        if (status != SULFUR_STATUS_SUCCESS) break;
        material.surface.diffuse = i < 4U ? (sulfur_vec3f){.94f,.76f,.48f} : (sulfur_vec3f){.29f,.66f,.93f};
        material.metallic = fminf(1.f,fmaxf(0.f,(i < 4U ? 1.f : 0.f)+controls->metallic_bias));
        material.roughness = fminf(1.f,fmaxf(.045f,.075f + .25f*(i%4U)+controls->roughness_bias));
        if (i == 7U) {
            material.surface.properties.traditional.specular = (sulfur_vec3f){.75f,.75f,.75f};
            material.surface.properties.traditional.shininess = .85f;
        }
        status = sulfur_graphics_draw_spatial_lit(target,demo->sphere,&material,&lighting,models[i],view,projection,depth);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_set_orthographic(target,0,width,0,height);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_fill_rect(target,0,0,width,85,(sulfur_graphics_color){.06f,.08f,.11f,.88f});
    const char *const names[] = {"Uniform", "Procedural sky", "HDR panorama", "Six cubemap faces"};
    const char *const maps[] = {"Radiance", "Irradiance", "Prefiltered reflection"};
    const char *const tones[] = {"None", "Reinhard", "ACES"};
    char title[256];
    snprintf(title,sizeof(title),"%s   %s   Diffuse %.1f   Specular %.1f   %+.2f EV   %s", names[controls->selection],
        maps[controls->preview], controls->diffuse_strength, controls->specular_strength,controls->exposure,tones[controls->tone_map]);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_draw_text(target,title,18,30,24,width-36,white);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_draw_text(target,
        "E Environment   Q/Z Rotate   1/2 Diffuse   3/4 Specular   PgUp/PgDn Intensity   B Background   V Preview",18,53,14,width-36,white);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_draw_text(target,
        "R/F Roughness   M/N Metallic   -/= Exposure   T Tone mapping   L Direct light and shadow",18,73,14,width-36,white);
    return status;
}

static sulfur_status run(bool headless, bool pbr, size_t limit, lighting_demo mode, const char *panorama)
{
    gallery demo = {0};
    sulfur_window_context *windows = NULL;
    sulfur_window *window = NULL;
    sulfur_pane *pane = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_event_subscription subscription;
    spotlight_controls controls = {
        .inner = .18f, .outer = .43f, .range = 3.1f, .pbr = pbr, .tone_map = SULFUR_GRAPHICS_TONE_MAP_ACES,
        .mode = mode, .selection = 1U, .background = true, .dimension = 1.f, .light_intensity = 1.f,
        .diffuse_strength = 1.f, .specular_strength = 1.f,
    };
    if (panorama != NULL) controls.selection = 2U;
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
        config.title = mode == LIGHTING_DEMO_ENVIRONMENT ? "Sulfur Environmental Lighting" :
            mode == LIGHTING_DEMO_AREA ? "Sulfur Area Lighting" : "Sulfur Surface Materials";
        config.width = WIDTH;
        config.height = HEIGHT;
        config.min_width = 750U;
        config.min_height = 645U;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_create(windows, &config, &window);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_default_pane(window, &pane);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_context_get_graphics(windows, &graphics);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_window_info info;
            status = sulfur_window_get_info(window, &info);
            if (status == SULFUR_STATUS_SUCCESS) {
                controls.window_id = info.id;
                status = sulfur_event_context_create(NULL, &events);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_event_loop_create(events, NULL, &loop);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_attach_event_loop(windows, loop);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_input_context_create(&input);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_event_on(events, &sulfur_input_event_type, 0, spotlight_key, &controls, &subscription);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_attach_input(windows, input);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = prepare(graphics, &demo);
        if (status == SULFUR_STATUS_SUCCESS) status = prepare_lighting_demo(graphics, &demo, mode, panorama);
    }
    const struct timespec delay = {.tv_nsec = 16666667L};
    struct timespec started;
    if (status == SULFUR_STATUS_SUCCESS && clock_gettime(CLOCK_MONOTONIC, &started) != 0) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    size_t frames = 0U;
    float time = 0.f;
    while (status == SULFUR_STATUS_SUCCESS && (headless || !sulfur_window_should_close(window)) &&
           (limit == 0U || frames < limit)) {
        sulfur_window_info info = {.logical_width = WIDTH, .logical_height = HEIGHT};
        if (!headless) {
            status = sulfur_event_loop_poll(loop);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_event_loop_dispatch(loop, 0, NULL);
            }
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
        if (!controls.paused) {
            time += headless ? .08f :
                fminf(.10f, (float)((double)(now.tv_sec - started.tv_sec) +
                    (double)(now.tv_nsec - started.tv_nsec) * 1.0e-9));
        }
        started = now;
        if (controls.pbr && mode == LIGHTING_DEMO_MATERIALS) {
            if (demo.hdr == NULL) {
                status = sulfur_graphics_offscreen_target_create_hdr(graphics, WIDTH, HEIGHT, &demo.hdr);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = render_pbr(&demo, &controls, time);
            }
            if (status == SULFUR_STATUS_UNSUPPORTED && !headless) {
                controls.pbr = false;
                fputs("The selected Vulkan device cannot blend and sample an RGBA32F target.\n", stderr);
                status = SULFUR_STATUS_SUCCESS;
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
        sulfur_graphics_target *target = NULL;
        if (!headless) {
            status = sulfur_window_frame_begin(window, &target);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        status = sulfur_pane_frame_begin(pane, &target);
        if (status == SULFUR_STATUS_SUCCESS) {
            const float width = (float)info.logical_width, height = (float)info.logical_height;
            if (mode == LIGHTING_DEMO_ENVIRONMENT) {
                if (headless && panorama == NULL) controls.selection = (unsigned)((frames + 1U) % 4U);
                status = draw_environment_demo(target, &demo, width, height, &controls);
            } else if (mode == LIGHTING_DEMO_AREA) {
                status = draw_area_demo(target, &demo, width, height, &controls, time);
            } else {
                status = controls.pbr ? show_pbr(target, &demo, width, height, &controls) :
                    draw(target, &demo, width, height, time, &controls);
            }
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
    sulfur_graphics_target_destroy(demo.hdr);
    sulfur_graphics_target_destroy(demo.shadow_atlas);
    for (size_t i = 0U; i < 4U; ++i) {
        if (demo.environments[i] == NULL) continue;
        const sulfur_status end = sulfur_graphics_environment_destroy(demo.environments[i]);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (demo.disk != NULL) {
        const sulfur_status end = sulfur_graphics_geometry_destroy(demo.disk);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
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
    if (demo.receiver != NULL) {
        sulfur_status end = sulfur_graphics_geometry_destroy(demo.receiver);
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
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("Rendered %zu surface material frames %s\n", frames, headless ? "offscreen" : "on Wayland");
    }
    return status;
}

int main(int argc, char **argv)
{
    bool headless = false;
    bool pbr = true;
    lighting_demo mode = LIGHTING_DEMO_MATERIALS;
    const char *panorama = NULL;
    size_t limit = 0U;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--area") == 0) {
            mode = LIGHTING_DEMO_AREA;
        } else if (strcmp(argv[i], "--environment") == 0) {
            mode = LIGHTING_DEMO_ENVIRONMENT;
        } else if (strcmp(argv[i], "--panorama") == 0 && i + 1 < argc) {
            panorama = argv[++i];
            mode = LIGHTING_DEMO_ENVIRONMENT;
        } else if (strcmp(argv[i], "--traditional") == 0) {
            pbr = false;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc && argv[i + 1][0] != '-') {
            char *end = NULL;
            errno = 0;
            unsigned long long count = strtoull(argv[++i], &end, 10);
            if (count == 0U || count > SIZE_MAX || errno != 0 || *end != '\0') {
                fputs("Usage: materials [--headless] [--traditional | --area | --environment | --panorama FILE] [--frames N]\n", stderr);
                return 2;
            }
            limit = (size_t)count;
        } else {
            fputs("Usage: materials [--headless] [--traditional | --area | --environment | --panorama FILE] [--frames N]\n", stderr);
            return 2;
        }
    }
    sulfur_status status = run(headless, pbr, headless && limit == 0U ? 1U : limit, mode, panorama);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Surface Materials failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
