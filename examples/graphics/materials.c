#define _POSIX_C_SOURCE 200809L

#include <sulfur/graphics.h>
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

typedef struct gallery {
    sulfur_graphics_geometry *sphere;
    sulfur_graphics_geometry *receiver;
    sulfur_graphics_texture *maps[MAP_COUNT];
    sulfur_graphics_target *hdr;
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
} spotlight_controls;

static sulfur_event_flow spotlight_key(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    spotlight_controls *controls = user;
    if (event->window_id != controls->window_id ||
        (event->kind != SULFUR_INPUT_KEY_PRESSED && event->kind != SULFUR_INPUT_KEY_REPEATED)) {
        return SULFUR_EVENT_CONTINUE;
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

static sulfur_status run(bool headless, bool pbr, size_t limit)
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
    };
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
        if (controls.pbr) {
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
            status = controls.pbr
                ? show_pbr(target, &demo, (float)info.logical_width, (float)info.logical_height, &controls)
                : draw(target, &demo, (float)info.logical_width, (float)info.logical_height, time, &controls);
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
    size_t limit = 0U;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--traditional") == 0) {
            pbr = false;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc && argv[i + 1][0] != '-') {
            char *end = NULL;
            errno = 0;
            unsigned long long count = strtoull(argv[++i], &end, 10);
            if (count == 0U || count > SIZE_MAX || errno != 0 || *end != '\0') {
                fputs("Usage: materials [--headless] [--traditional] [--frames N]\n", stderr);
                return 2;
            }
            limit = (size_t)count;
        } else {
            fputs("Usage: materials [--headless] [--traditional] [--frames N]\n", stderr);
            return 2;
        }
    }
    sulfur_status status = run(headless, pbr, headless && limit == 0U ? 1U : limit);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Surface Materials failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
