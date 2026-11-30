#define _POSIX_C_SOURCE 200809L
#include <sulfur/math/arithmetic.h>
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

enum { WIDTH = 1050, HEIGHT = 720, ATLAS_SIZE = 2048, OBJECT_COUNT = 5, MAX_VIEWS = 11 };

typedef struct shadow_controls {
    uint64_t window_id;
    bool shadows, cast, receive, paused, atlas_visible, invalidate;
    bool lights[3];
    uint32_t resolution, radius, cascades;
    float depth_bias, normal_bias, light_x, light_angle;
    sulfur_graphics_shadow_update update;
} shadow_controls;

typedef struct shadow_scene {
    sulfur_graphics_context *graphics;
    sulfur_graphics_target *atlas;
    sulfur_graphics_geometry *plane, *cube;
    sulfur_graphics_texture *checker, *cutout;
} shadow_scene;

static sulfur_event_flow on_key(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    shadow_controls *controls = user;
    if (event->window_id != controls->window_id || (event->kind != SULFUR_INPUT_KEY_PRESSED &&
        event->kind != SULFUR_INPUT_KEY_REPEATED)) {
        return SULFUR_EVENT_CONTINUE;
    }
    switch (event->control_index) {
    case KEY_LEFT: controls->light_x = fmaxf(-3.f, controls->light_x - .15f); return SULFUR_EVENT_CONTINUE;
    case KEY_RIGHT: controls->light_x = fminf(3.f, controls->light_x + .15f); return SULFUR_EVENT_CONTINUE;
    case KEY_UP: controls->light_angle = fminf(1.5f, controls->light_angle + .06f); return SULFUR_EVENT_CONTINUE;
    case KEY_DOWN: controls->light_angle = fmaxf(-1.5f, controls->light_angle - .06f); return SULFUR_EVENT_CONTINUE;
    case KEY_MINUS: controls->depth_bias = fmaxf(0.f, controls->depth_bias - .0002f); return SULFUR_EVENT_CONTINUE;
    case KEY_EQUAL: controls->depth_bias = fminf(.02f, controls->depth_bias + .0002f); return SULFUR_EVENT_CONTINUE;
    case KEY_Q: controls->normal_bias = fmaxf(0.f, controls->normal_bias - .005f); return SULFUR_EVENT_CONTINUE;
    case KEY_W: controls->normal_bias = fminf(.25f, controls->normal_bias + .005f); return SULFUR_EVENT_CONTINUE;
    default: break;
    }
    if (event->kind == SULFUR_INPUT_KEY_PRESSED) {
        switch (event->control_index) {
        case KEY_1: controls->lights[0] = !controls->lights[0]; break;
        case KEY_2: controls->lights[1] = !controls->lights[1]; break;
        case KEY_3: controls->lights[2] = !controls->lights[2]; break;
        case KEY_S: controls->shadows = !controls->shadows; break;
        case KEY_X: controls->cast = !controls->cast; break;
        case KEY_V: controls->receive = !controls->receive; break;
        case KEY_SPACE: controls->paused = !controls->paused; break;
        case KEY_A: controls->atlas_visible = !controls->atlas_visible; break;
        case KEY_I: controls->invalidate = true; break;
        case KEY_R: controls->resolution = controls->resolution < 512U ? 2U * controls->resolution : 128U; break;
        case KEY_F: controls->radius = (controls->radius + 1U) % 5U; break;
        case KEY_C: controls->cascades = controls->cascades % 4U + 1U; break;
        case KEY_U: controls->update = (sulfur_graphics_shadow_update)((controls->update + 1U) % 3U); break;
        default: break;
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status prepare(shadow_scene *scene)
{
    const float plane[] = {-1,-1,0, 1,-1,0, 1,1,0, -1,1,0};
    const float normals[] = {0,0,1, 0,0,1, 0,0,1, 0,0,1};
    const float uv[] = {0, 0, 1, 0, 1, 1, 0, 1};
    const uint32_t indices[] = {0,1,2, 0,2,3};
    const sulfur_graphics_geometry_desc plane_desc = {.positions = plane, .position_components = 3U,
        .vertex_count = 4U, .normals = normals, .texcoords = uv, .indices = indices, .index_count = 6U};
    sulfur_status status = sulfur_graphics_geometry_create(scene->graphics, &plane_desc, &scene->plane);
    const sulfur_vec3f face_normals[] = {{1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1}};
    float cube[36][3], cube_normals[36][3];
    for (size_t face = 0U; face < 6U; ++face) {
        const sulfur_vec3f n = face_normals[face];
        const sulfur_vec3f axis = face == 2U || face == 3U ? (sulfur_vec3f){0,0,1} : (sulfur_vec3f){0,1,0};
        const sulfur_vec3f u = sulfur_vec3f_cross(axis, n), v = sulfur_vec3f_cross(n, u);
        for (size_t i = 0U; i < 6U; ++i) {
            const uint32_t corner = indices[i];
            const sulfur_vec3f p = sulfur_vec3f_add(n, sulfur_vec3f_add(
                sulfur_vec3f_scale(u, plane[3U * corner]), sulfur_vec3f_scale(v, plane[3U * corner + 1U])));
            const size_t vertex = 6U * face + i;
            memcpy(cube[vertex], (float[]){p.x, p.y, p.z}, sizeof(cube[vertex]));
            memcpy(cube_normals[vertex], (float[]){n.x, n.y, n.z}, sizeof(cube_normals[vertex]));
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_graphics_geometry_desc desc = {.positions = cube[0], .normals = cube_normals[0],
            .position_components = 3U, .vertex_count = 36U};
        status = sulfur_graphics_geometry_create(scene->graphics, &desc, &scene->cube);
    }
    uint8_t checker[] = {119,133,155,255, 150,164,185,255, 150,164,185,255, 119,133,155,255};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(scene->graphics, 2U, 2U, checker, &scene->checker);
    }
    uint8_t mask[64][64][4];
    for (size_t y = 0U; y < 64U; ++y) {
        for (size_t x = 0U; x < 64U; ++x) {
            const size_t offset = (x + y) % 16U;
            const bool stripe = offset < 5U || (x + 64U - y) % 16U < 5U;
            memcpy(mask[y][x], (uint8_t[]){238, 200, 102, stripe ? 255U : 0U}, 4U);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create(scene->graphics, 64U, 64U, mask[0][0], &scene->cutout);
    }
    return status;
}

static sulfur_mat4f model(sulfur_vec3f position, sulfur_vec3f scale, float yaw)
{
    return sulfur_transform_compose_f32(sulfur_transform_translation_f32(position), sulfur_transform_compose_f32(
        sulfur_transform_rotate_y_f32(yaw), sulfur_transform_scale_f32(scale)));
}

static sulfur_status frame(shadow_scene *scene, sulfur_window *window, sulfur_graphics_target *target,
    shadow_controls *controls, uint32_t width, uint32_t height, float time)
{
    const sulfur_mat4f view = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){0, -.15f, -8.5f}),
        sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(.56f), sulfur_transform_rotate_y_f32(-.2f)));
    sulfur_graphics_shadow_camera camera = {.view = view, .near_plane = .5f, .far_plane = 30.f,
        .transition_fraction = .13f, .split_balance = .05f};
    sulfur_status status = sulfur_transform_perspective_f32(.9f, (float)width / height,
        camera.near_plane, camera.far_plane, &camera.projection);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .enabled = true, .color = {.78f, .85f, 1}, .intensity = .34f},
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = controls->lights[0], .color = {1, .91f, .74f},
         .intensity = 1.2f, .direction = {-.65f, -1.f, -.48f}, .shadow_view_count = controls->cascades,
         .shadow_distance = 18.f},
        {.type = SULFUR_GRAPHICS_LIGHT_POINT, .enabled = controls->lights[1], .color = {.35f, .76f, 1},
         .intensity = 13.f, .position = {-2.5f + .5f * cosf(time) + controls->light_x, 1.9f, .8f},
         .range = 8.f, .shadow_view_count = 6U},
        {.type = SULFUR_GRAPHICS_LIGHT_SPOT, .enabled = controls->lights[2], .color = {1, .38f, .25f},
         .intensity = 28.f, .position = {2.7f + controls->light_x, 3.2f, 2.5f},
         .direction = {-.34f + controls->light_angle, -.9f, -.65f + .2f * sinf(time)},
         .inner_cone = .31f, .outer_cone = .64f, .range = 12.f, .shadow_view_count = 1U},
    };
    sulfur_graphics_lighting lighting = {.lights = lights, .light_count = sizeof(lights) / sizeof(lights[0])};
    sulfur_graphics_shadow_view shadow_views[MAX_VIEWS] = {0};
    for (size_t i = 1U; i < lighting.light_count; ++i) {
        sulfur_graphics_light *light = &lights[i];
        if (!controls->shadows || !light->enabled) {
            light->shadow_view_count = 0U;
            continue;
        }
        light->first_shadow_view = (uint32_t)lighting.shadow_view_count;
        light->shadow_resolution = controls->resolution;
        light->shadow_near = .12f;
        light->shadow_intensity = .92f;
        light->shadow_depth_bias = controls->depth_bias;
        light->shadow_normal_bias = controls->normal_bias;
        light->shadow_filter = controls->radius > 0U ? SULFUR_GRAPHICS_SHADOW_PCF : SULFUR_GRAPHICS_SHADOW_HARD;
        light->shadow_filter_radius = controls->radius;
        light->shadow_update = controls->update;
        status = sulfur_graphics_shadow_views(light, i == 1U ? &camera : NULL, NULL,
            shadow_views + light->first_shadow_view, light->shadow_view_count);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        lighting.shadow_view_count += light->shadow_view_count;
    }
    lighting.shadow_views = shadow_views;
    const sulfur_graphics_shading_model shading[] = {SULFUR_GRAPHICS_SHADING_PBR, SULFUR_GRAPHICS_SHADING_PBR,
        SULFUR_GRAPHICS_SHADING_TRADITIONAL, SULFUR_GRAPHICS_SHADING_PBR, SULFUR_GRAPHICS_SHADING_TRADITIONAL};
    const sulfur_vec3f colors[] = {{.9f, .9f, .92f}, {.92f, .59f, .3f}, {.38f, .72f, .72f}, {1, 1, 1}, {.79f, .41f, .47f}};
    sulfur_graphics_lit_material materials[OBJECT_COUNT];
    for (size_t i = 0U; i < OBJECT_COUNT; ++i) {
        (void)sulfur_graphics_lit_material_init(&materials[i], shading[i]);
        materials[i].surface.diffuse = colors[i];
    }
    materials[0].receive_shadows = controls->receive;
    materials[0].surface.diffuse_map = (sulfur_graphics_material_map){scene->checker, SULFUR_GRAPHICS_FILTER_NEAREST};
    materials[0].surface.diffuse_sampling = (sulfur_graphics_map_sampling){.repeat = true, .transform = true, .scale = {6, 6}};
    materials[1].metallic = .32f;
    materials[1].roughness = .28f;
    materials[2].surface.properties.traditional.specular = (sulfur_vec3f){.42f, .48f, .5f};
    materials[3].surface.coverage = SULFUR_GRAPHICS_COVERAGE_MASKED;
    materials[3].surface.double_sided = true;
    materials[3].surface.diffuse_map = (sulfur_graphics_material_map){scene->cutout, SULFUR_GRAPHICS_FILTER_NEAREST};
    const sulfur_mat4f matrices[] = {
        sulfur_transform_compose_f32(sulfur_transform_translation_f32((sulfur_vec3f){0, -1, 0}),
            sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(-.5f * SULFUR_MATH_PI_F32),
                sulfur_transform_scale_uniform_f32(5.f))),
        model((sulfur_vec3f){.95f * sinf(time), -.04f, .6f}, (sulfur_vec3f){.62f, .85f, .62f}, .76f * time),
        model((sulfur_vec3f){-2.1f, -.46f, -1.3f}, (sulfur_vec3f){.72f, .54f, .68f}, .3f),
        model((sulfur_vec3f){2.f, .16f, -.65f}, (sulfur_vec3f){.83f, 1.13f, 1}, -.44f),
        model((sulfur_vec3f){.2f, -.68f, -2.7f}, (sulfur_vec3f){.67f, .32f, .67f}, 0),
    };
    sulfur_graphics_shadow_caster casters[OBJECT_COUNT];
    for (size_t i = 0U; i < OBJECT_COUNT; ++i) {
        casters[i] = (sulfur_graphics_shadow_caster){.geometry = i == 0U || i == 3U ? scene->plane : scene->cube,
            .model = matrices[i], .material = &materials[i].surface, .skip = i == 0U || (i == 1U && !controls->cast)};
    }
    if (lighting.shadow_view_count != 0U) {
        if (scene->atlas == NULL) {
            status = sulfur_graphics_shadow_atlas_create(scene->graphics, ATLAS_SIZE, ATLAS_SIZE,
                UINT64_C(24) * 1024U * 1024U, &scene->atlas);
        }
        if (status == SULFUR_STATUS_SUCCESS && controls->invalidate) {
            status = sulfur_graphics_shadow_invalidate(scene->atlas, NULL);
            controls->invalidate = false;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_shadow_pack(ATLAS_SIZE, ATLAS_SIZE, shadow_views, lighting.shadow_view_count);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_shadow_render(scene->atlas, shadow_views, lighting.shadow_view_count, casters, OBJECT_COUNT);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_get_texture(scene->atlas, &lighting.shadow_atlas);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    status = window != NULL ? sulfur_window_frame_begin(window, &target) : sulfur_graphics_begin(target, width, height, 1);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_clear(target, (sulfur_graphics_color){.10f, .145f, .21f, 1.f});
    const sulfur_graphics_depth_state depth = {.test = true, .write = true};
    for (size_t i = 0U; i < OBJECT_COUNT && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_graphics_draw_spatial_lit(target, casters[i].geometry, &materials[i], &lighting,
            matrices[i], view, camera.projection, depth);
    }
    if (status == SULFUR_STATUS_SUCCESS && controls->atlas_visible && lighting.shadow_atlas != NULL) {
        const float size = fminf((float)width * .28f, (float)height * .38f);
        status = sulfur_graphics_draw_shadow_atlas(target, width - size - 18.f, 118.f, size, size, lighting.shadow_atlas);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 0, 0, (float)width, 102.f, (sulfur_graphics_color){.08f,.11f,.17f,.96f});
    }
    const sulfur_graphics_color text = {.red = .89f, .green = .93f, .blue = 1.f, .alpha = 1.f};
    const char *const policies[] = {"Every frame", "When invalidated", "Manual"};
    char detail[240];
    snprintf(detail, sizeof(detail), "%s   %u px   %u cascades   %s radius %u   %s   Depth %.4f / Normal %.3f",
        controls->shadows ? "Shadows on" : "Shadows off", controls->resolution, controls->cascades,
        controls->radius == 0U ? "Hard" : "PCF", controls->radius, policies[controls->update], controls->depth_bias, controls->normal_bias);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, detail, 18.f, 26.f, 17.f, width - 36.f, text);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "1 Sun   2 Point   3 Spot   Arrows Move/Aim   R Resolution   F Filter   C Cascades   -/= Depth   Q/W Normal",
            18.f, 53.f, 14.f, width - 36.f, text);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, "S Shadows   X Cube casts   V Floor receives   U Update policy   I Invalidate   A Atlas   Space Pause",
            18.f, 79.f, 14.f, width - 36.f, text);
    }
    const sulfur_status end = window != NULL ? sulfur_window_frame_end(window) : sulfur_graphics_end(target);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

int main(int argc, char **argv)
{
    bool headless = false;
    size_t limit = 0U;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc && argv[i + 1][0] != '-') {
            char *end;
            errno = 0;
            const unsigned long long value = strtoull(argv[++i], &end, 10);
            if (value == 0U || value > SIZE_MAX || *end != '\0' || errno != 0) {
                fputs("Usage: shadows [--headless] [--frames N]\n", stderr);
                return 2;
            }
            limit = (size_t)value;
        } else {
            fputs("Usage: shadows [--headless] [--frames N]\n", stderr);
            return 2;
        }
    }
    if (headless && limit == 0U) {
        limit = 1U;
    }
    shadow_scene scene = {0};
    sulfur_window_context *windows = NULL;
    sulfur_window *window = NULL;
    sulfur_graphics_target *offscreen = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_event_subscription subscription;
    shadow_controls controls = {.shadows = true, .cast = true, .receive = true, .lights = {true, true, true},
        .resolution = 256, .radius = 1, .cascades = 3, .depth_bias = .0006f, .normal_bias = .025f,
        .update = SULFUR_GRAPHICS_SHADOW_WHEN_INVALIDATED};
    sulfur_status status;
    if (headless) {
        status = sulfur_graphics_context_create(&scene.graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_offscreen_target_create(scene.graphics, WIDTH, HEIGHT, &offscreen);
        }
    } else {
        sulfur_window_config config;
        sulfur_window_config_default(&config);
        config.title = "Sulfur Spatial Shadows";
        config.width = WIDTH;
        config.height = HEIGHT;
        config.min_width = 640U;
        config.min_height = 460U;
        status = sulfur_window_context_create(&windows);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_create(windows, &config, &window);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_context_get_graphics(windows, &scene.graphics);
        }
        sulfur_window_info info;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_info(window, &info);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            controls.window_id = info.id;
            status = sulfur_event_context_create(NULL, &events);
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
            status = sulfur_event_on(events, &sulfur_input_event_type, 0, on_key, &controls, &subscription);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_attach_input(windows, input);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = prepare(&scene);
    }
    size_t frames = 0U;
    float elapsed = 0.f;
    const struct timespec delay = {.tv_nsec = 16666667L};
    while (status == SULFUR_STATUS_SUCCESS && (limit == 0U || frames < limit)) {
        sulfur_window_info info = {.logical_width = WIDTH, .logical_height = HEIGHT};
        if (window != NULL) {
            status = sulfur_event_loop_poll(loop);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_event_loop_dispatch(loop, 0U, NULL);
            }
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
        }
        status = frame(&scene, window, offscreen, &controls, info.logical_width, info.logical_height, elapsed);
        if (status == SULFUR_STATUS_SUCCESS) {
            ++frames;
        }
        if (!controls.paused) {
            elapsed += .035f;
        }
        if (window != NULL) {
            (void)nanosleep(&delay, NULL);
        }
    }
    sulfur_status cleanup = sulfur_window_destroy_checked(window);
    sulfur_graphics_target_destroy(offscreen);
    sulfur_graphics_target_destroy(scene.atlas);
    if (scene.cutout != NULL) {
        const sulfur_status end = sulfur_graphics_texture_destroy(scene.cutout);
        if (cleanup == SULFUR_STATUS_SUCCESS) {
            cleanup = end;
        }
    }
    if (scene.checker != NULL) {
        const sulfur_status end = sulfur_graphics_texture_destroy(scene.checker);
        if (cleanup == SULFUR_STATUS_SUCCESS) {
            cleanup = end;
        }
    }
    if (scene.cube != NULL) {
        const sulfur_status end = sulfur_graphics_geometry_destroy(scene.cube);
        if (cleanup == SULFUR_STATUS_SUCCESS) {
            cleanup = end;
        }
    }
    if (scene.plane != NULL) {
        const sulfur_status end = sulfur_graphics_geometry_destroy(scene.plane);
        if (cleanup == SULFUR_STATUS_SUCCESS) {
            cleanup = end;
        }
    }
    if (windows != NULL) {
        const sulfur_status end = sulfur_window_context_destroy_checked(windows);
        if (cleanup == SULFUR_STATUS_SUCCESS) {
            cleanup = end;
        }
    } else if (scene.graphics != NULL) {
        const sulfur_status end = sulfur_graphics_context_destroy(scene.graphics);
        if (cleanup == SULFUR_STATUS_SUCCESS) {
            cleanup = end;
        }
    }
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = cleanup;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Spatial shadows failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    printf("Rendered %zu shadow frames %s\n", frames, headless ? "offscreen" : "on Wayland");
    return 0;
}
