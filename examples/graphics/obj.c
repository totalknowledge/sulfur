#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/obj.h>
#include <sulfur/graphics_mesh.h>
#include <sulfur/input.h>
#include <sulfur/window.h>

#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct viewer {
    sulfur_window *window;
    sulfur_input_context *input;
    uint64_t window_id;
    bool dragging;
    bool orthographic;
    bool unlit;
    bool textures_disabled;
    float yaw, pitch, zoom;
    double x, y;
} viewer;

static sulfur_event_flow input_event(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    viewer *state = user;
    if (event->window_id != state->window_id) {
        return SULFUR_EVENT_CONTINUE;
    }
    switch (event->kind) {
    case SULFUR_INPUT_BUTTON_PRESSED:
    case SULFUR_INPUT_BUTTON_RELEASED: {
        sulfur_input_control control;
        if (sulfur_input_control_get(state->input, event->device_id, event->control_index, &control) ==
                SULFUR_STATUS_SUCCESS && control.native_code == BTN_LEFT) {
            state->dragging = event->kind == SULFUR_INPUT_BUTTON_PRESSED;
            state->x = event->x;
            state->y = event->y;
        }
        break;
    }
    case SULFUR_INPUT_POINTER_LEFT:
        state->dragging = false;
        break;
    case SULFUR_INPUT_POINTER_MOVED:
        if (state->dragging) {
            state->yaw += (float)(event->x - state->x) * .009f;
            state->pitch = fmaxf(-1.5f, fminf(1.5f, state->pitch + (float)(event->y - state->y) * .009f));
            state->x = event->x;
            state->y = event->y;
        }
        break;
    case SULFUR_INPUT_SCROLLED:
        if (event->control_index == 0) {
            state->zoom = fmaxf(.65f, fminf(8.f, state->zoom * expf((float)-event->value * .14f)));
        }
        break;
    case SULFUR_INPUT_KEY_PRESSED:
        switch (event->control_index) {
        case KEY_R:
            state->yaw = -.34f;
            state->pitch = .26f;
            state->zoom = 1.f;
            state->orthographic = false;
            state->unlit = false;
            state->textures_disabled = false;
            break;
        case KEY_P:
            state->orthographic = !state->orthographic;
            break;
        case KEY_L:
            state->unlit = !state->unlit;
            break;
        case KEY_T:
            state->textures_disabled = !state->textures_disabled;
            break;
        case KEY_ESC:
            (void)sulfur_window_request_close(state->window);
            break;
        default:
            break;
        }
        break;
    default:
        break;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status draw_model(sulfur_window *window, sulfur_graphics_target *offscreen, const sulfur_graphics_mesh *mesh,
    const sulfur_mesh_bounds *bounds, const viewer *state)
{
    sulfur_window_info info = {.logical_width=900U,.logical_height=640U};
    sulfur_status status = offscreen != NULL ? SULFUR_STATUS_SUCCESS : sulfur_window_get_info(window, &info);
    if (status != SULFUR_STATUS_SUCCESS || info.logical_width == 0 || info.logical_height == 0) {
        return status;
    }
    const float aspect = (float)info.logical_width / (float)info.logical_height;
    const float fit = fminf(1.f, aspect);
    const double radius = bounds->radius > 0.0 ? bounds->radius : 1.0;
    const float extent = 1.12f * state->zoom / fit;
    const float distance = extent / sinf(.43f);
    const sulfur_vec3f center = {(float)-bounds->center.x, (float)-bounds->center.y,
                                 (float)-bounds->center.z};
    const sulfur_mat4f centered = sulfur_transform_compose_f32(
        sulfur_transform_scale_uniform_f32((float)(1.0 / radius)), sulfur_transform_translation_f32(center));
    const sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .enabled = true, .color = {.77f, .85f, 1.f}, .intensity = .72f},
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true, .color = {1.f, .95f, .86f},
         .intensity = .98f, .direction = {-.48f, -.65f, -1.f}},
        {.type = SULFUR_GRAPHICS_LIGHT_POINT, .enabled = true, .color = {.59f, .78f, 1.f},
         .intensity = 1.6f, .position = {1.8f, .45f, 1.45f}, .minimum_distance = .8f},
    };
    sulfur_graphics_mesh_draw draw = {
        .model = sulfur_transform_compose_f32(sulfur_transform_rotate_x_f32(state->pitch),
            sulfur_transform_compose_f32(sulfur_transform_rotate_y_f32(state->yaw), centered)),
        .view = sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -distance}),
        .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK},
        .lights = lights, .light_count = sizeof(lights) / sizeof(lights[0]), .unlit = state->unlit,
        .disabled_maps = state->textures_disabled ? SULFUR_GRAPHICS_MESH_MAP_ALL : 0U,
    };
    if (state->orthographic) {
        status = sulfur_transform_orthographic_f32(-extent * aspect, extent * aspect,
            -extent, extent, .025f, distance + 4.0f, &draw.projection);
    } else {
        status = sulfur_transform_perspective_f32(.86f, aspect, .025f, distance + 4.0f, &draw.projection);
    }
    sulfur_graphics_target *target = offscreen;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = offscreen != NULL ? sulfur_graphics_begin(target,900U,640U,1U) : sulfur_window_frame_begin(window,&target);
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_clear(target, (sulfur_graphics_color){.055f, .075f, .11f, 1});
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_draw_mesh(target, mesh, &draw);
        }
        sulfur_status end = offscreen != NULL ? sulfur_graphics_end(target) : sulfur_window_frame_end(window);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static double seconds(void)
{
    struct timespec now;
    return clock_gettime(CLOCK_MONOTONIC, &now) == 0 ? (double)now.tv_sec + now.tv_nsec * 1e-9 : 0;
}

int main(int argc, char **argv)
{
    sulfur_obj_config load;
    sulfur_obj_config_default(&load);
    const char *path = NULL;
    size_t limit = 0;
    bool headless = false, textures_disabled = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i],"--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i],"--without-maps") == 0) {
            textures_disabled = true;
        } else if (strcmp(argv[i], "--geometry-only") == 0) {
            load.load_materials = false;
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc && argv[i + 1][0] >= '1' &&
                   argv[i + 1][0] <= '9') {
            char *end;
            errno = 0;
            unsigned long long value = strtoull(argv[++i], &end, 10);
            if (errno != 0 || *end != '\0' || value > SIZE_MAX) {
                return EXIT_FAILURE;
            }
            limit = (size_t)value;
        } else if (path == NULL && argv[i][0] != '-') {
            path = argv[i];
        } else {
            fprintf(stderr, "Usage: %s [--headless] [--geometry-only] [--without-maps] [--frames N] [model.obj]\n", argv[0]);
            return EXIT_FAILURE;
        }
    }
    if (path == NULL) {
        path = "examples/graphics/sample.obj";
    }
    sulfur_obj_diagnostic diagnostic;
    sulfur_obj *obj = NULL;
    sulfur_status status = sulfur_obj_load_file(path, &load, &diagnostic, &obj);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s:%zu: %s (%s)\n", diagnostic.file, diagnostic.line, diagnostic.reason,
            sulfur_status_string(status));
        return EXIT_FAILURE;
    }
    const sulfur_mesh_asset *asset = sulfur_obj_get_mesh(obj);
    const sulfur_mesh_bounds bounds = asset->bounds;
    printf("%s: %u vertices, %u indices, %u sections, %u materials, %u textures\n",
        path, asset->vertex_count, asset->index_count, asset->section_count, asset->material_count, asset->image_count);
    sulfur_window_context *windows = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_mesh *mesh = NULL;
    sulfur_graphics_target *offscreen = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_event_subscription input_subscription;
    viewer state = {.yaw = -.34f, .pitch = .26f, .zoom = 1.f,.textures_disabled=textures_disabled};
    status = headless ? sulfur_graphics_context_create(&graphics) : sulfur_window_context_create(&windows);
    sulfur_window_config window_config;
    sulfur_window_config_default(&window_config);
    window_config.title = "Sulfur OBJ Viewer";
    window_config.width = 900;
    window_config.height = 640;
    window_config.resizable = true;
    if (status == SULFUR_STATUS_SUCCESS && headless) {
        status = sulfur_graphics_offscreen_target_create(graphics,900U,640U,&offscreen);
        if (limit == 0U) limit = 1U;
    }
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        status = sulfur_window_create(windows,&window_config,&state.window);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_context_get_graphics(windows,&graphics);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_mesh_create(graphics, asset, &mesh);
    }
    sulfur_obj_destroy(obj);
    sulfur_window_info info;
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        status = sulfur_window_get_info(state.window, &info);
    }
    bool attached = false;
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        state.window_id = info.id;
        sulfur_status input_status = sulfur_event_context_create(NULL, &events);
        if (input_status == SULFUR_STATUS_SUCCESS) {
            input_status = sulfur_event_loop_create(events, NULL, &loop);
        }
        if (input_status == SULFUR_STATUS_SUCCESS) {
            input_status = sulfur_window_attach_event_loop(windows, loop);
            attached = input_status == SULFUR_STATUS_SUCCESS;
        }
        if (input_status == SULFUR_STATUS_SUCCESS) {
            input_status = sulfur_input_context_create(&state.input);
        }
        if (input_status == SULFUR_STATUS_SUCCESS) {
            input_status = sulfur_event_on(events, &sulfur_input_event_type, 0, input_event, &state, &input_subscription);
        }
        if (input_status == SULFUR_STATUS_SUCCESS) {
            input_status = sulfur_window_attach_input(windows, state.input);
        }
        if (input_status == SULFUR_STATUS_SUCCESS) {
            puts("Drag to orbit. Scroll to zoom. R resets, P switches projection, L switches lighting, T toggles maps, Esc closes.");
        } else {
            fprintf(stderr, "Viewer input unavailable: %s\n", sulfur_status_string(input_status));
        }
    }
    size_t frames = 0;
    double previous = seconds();
    while (status == SULFUR_STATUS_SUCCESS && (headless || !sulfur_window_should_close(state.window)) &&
           (limit == 0 || frames < limit)) {
        if (attached) {
            status = sulfur_event_loop_wait_timeout(loop, 12000000);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_event_loop_dispatch(loop, 0, NULL);
            }
        } else if (!headless) {
            const struct timespec delay = {.tv_nsec = 12000000};
            (void)nanosleep(&delay, NULL);
            status = sulfur_window_poll_events(windows);
        }
        double now = seconds();
        if (!state.dragging) {
            state.yaw = remainderf(state.yaw + .48f * (float)fmin(.08, now - previous), 6.2831853f);
        }
        previous = now;
        if (status == SULFUR_STATUS_SUCCESS && (headless || !sulfur_window_should_close(state.window))) {
            status = draw_model(state.window,offscreen,mesh,&bounds,&state);
            ++frames;
        }
    }
    if (attached) {
        (void)sulfur_window_detach_event_loop(windows);
    }
    sulfur_graphics_target_destroy(offscreen);
    sulfur_window_destroy(state.window);
    sulfur_input_context_destroy(state.input);
    if (loop != NULL) {
        sulfur_event_loop_destroy(loop);
    }
    if (events != NULL) {
        sulfur_event_context_destroy(events);
    }
    if (mesh != NULL) {
        sulfur_status destroyed = sulfur_graphics_mesh_destroy(mesh);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = destroyed;
        }
    }
    sulfur_window_context_destroy(windows);
    if (headless && graphics != NULL) {
        const sulfur_status destroyed = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = destroyed;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "OBJ viewer: %s\n", sulfur_status_string(status));
    } else if (limit != 0) {
        printf("Rendered %zu OBJ frames %s\n", frames,headless ? "offscreen" : "on Wayland");
    }
    return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
}
