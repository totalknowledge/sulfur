#define _POSIX_C_SOURCE 200809L
#include "platform/platform_internal.h"
#ifndef _WIN32
#include <unistd.h>
#endif
#include "examples/graphics/gallery_arrows.h"

#include <sulfur/format/obj.h>
#include <sulfur/format/model.h>
#include <sulfur/format/scene_document.h>
#include <sulfur/graphics_scene.h>
#include <sulfur/input.h>
#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <errno.h>
#include "input/input_codes.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct obj_page {
    sulfur_scene_document *document;
    sulfur_scene_instance *instance;
    sulfur_graphics_scene_renderer *renderer;
    sulfur_vec3d center;
    float radius;
} obj_page;

typedef struct viewer {
    sulfur_window *window;
    sulfur_input_context *input;
    sulfur_ui_context *ui;
    sulfur_ui_button *arrows[2];
    unsigned page;
    uint64_t window_id;
    bool dragging;
    bool orthographic;
    bool unlit;
    bool textures_disabled;
    float yaw, pitch, zoom;
    double x, y;
} viewer;

static sulfur_event_flow change_page(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    viewer *state = user;
    if (event->kind != SULFUR_UI_ACTIVATED) return SULFUR_EVENT_CONTINUE;
    for (unsigned i = 0; i < 2; ++i) {
        if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(state->arrows[i]))) {
            state->page = 1 - state->page;
            return SULFUR_EVENT_STOP;
        }
    }
    return SULFUR_EVENT_CONTINUE;
}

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
        case KEY_PAGEUP:
        case KEY_PAGEDOWN:
            state->page = 1 - state->page;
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

static sulfur_status draw_model(sulfur_graphics_target *offscreen, const obj_page *page,
    const viewer *state, bool *presented)
{
    sulfur_window *window = state->window;
    const float radius = page->radius;
    sulfur_window_information info = {.logical_width=900U,.logical_height=640U};
    sulfur_status status = offscreen != NULL ? SULFUR_STATUS_SUCCESS : sulfur_window_get_information(window, &info);
    if (status != SULFUR_STATUS_SUCCESS || info.minimized || info.logical_width == 0 || info.logical_height == 0) {
        return status;
    }
    const float aspect = (float)info.logical_width / (float)info.logical_height;
    const float fit = fminf(1.f, aspect);
    const float extent = 1.12f * radius * state->zoom / fit;
    const float distance = extent / sinf(.43f);
    const sulfur_graphics_light lights[] = {
        {.type = SULFUR_GRAPHICS_LIGHT_AMBIENT, .enabled = true, .color = {.77f, .85f, 1.f}, .intensity = .72f},
        {.type = SULFUR_GRAPHICS_LIGHT_DIRECTIONAL, .enabled = true, .color = {1.f, .95f, .86f},
         .intensity = .98f, .direction = {-.48f, -.65f, -1.f}},
        {.type = SULFUR_GRAPHICS_LIGHT_POINT, .enabled = true, .color = {.59f, .78f, 1.f},
         .intensity = 1.6f, .position = {1.8f * radius, .45f * radius, 1.45f * radius}, .minimum_distance = .8f * radius},
    };
    const sulfur_mat4f rotation = sulfur_mat4f_multiply(sulfur_transform_rotate_x_f32(state->pitch),
        sulfur_transform_rotate_y_f32(state->yaw));
    sulfur_graphics_scene_draw draw = {
        .camera = {.view = sulfur_mat4f_multiply(sulfur_transform_translation_f32((sulfur_vec3f){0, 0, -distance}),
            rotation), .origin = page->center, .near_plane = .025f * radius, .far_plane = distance + 4.f * radius},
        .depth = {.test = true, .write = true, .cull = SULFUR_GRAPHICS_CULL_BACK},
        .fallback_lights = lights, .fallback_light_count = sizeof(lights) / sizeof(lights[0]), .unlit = state->unlit,
        .disabled_maps = state->textures_disabled ? SULFUR_GRAPHICS_MESH_MAP_ALL : 0U,
    };
    if (state->orthographic) {
        status = sulfur_transform_orthographic_f32(-extent * aspect, extent * aspect, -extent, extent,
            draw.camera.near_plane, draw.camera.far_plane, &draw.camera.projection);
    } else {
        status = sulfur_transform_perspective_f32(.86f, aspect, draw.camera.near_plane, draw.camera.far_plane,
            &draw.camera.projection);
    }
    sulfur_graphics_target *target = offscreen;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = offscreen != NULL ? sulfur_graphics_begin(target,900U,640U,1U) : sulfur_window_frame_begin(window,&target);
    }
    if (status == SULFUR_STATUS_SUCCESS && target != NULL) {
        status = sulfur_graphics_clear(target, (sulfur_graphics_color){.055f, .075f, .11f, 1});
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_scene_renderer_draw(page->renderer, target, &draw);
        }
        if (status == SULFUR_STATUS_SUCCESS && state->ui != NULL) {
            const char *title = state->page == 0 ? "1 / 2   OBJ with materials" : "2 / 2   OBJ geometry only";
            status = sulfur_graphics_draw_text(target, title, 112.f, 33.f, 19.f, (float)info.logical_width - 126.f,
                (sulfur_graphics_color){.91f, .94f, 1.f, 1.f});
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_ui_set_region(state->ui, info.id, 0, 0, info.logical_width, info.logical_height);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(state->ui, target, info.display_scale);
        }
        sulfur_status end = SULFUR_STATUS_SUCCESS;
        if (offscreen != NULL) {
            end = sulfur_graphics_end(target);
            *presented = end == SULFUR_STATUS_SUCCESS;
        } else {
            end = sulfur_window_frame_present(window, presented);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = end;
        }
    }
    return status;
}

static sulfur_status load_page(const char *path, bool geometry_only, sulfur_graphics_context *graphics, obj_page *page)
{
    sulfur_scene_document_diagnostic diagnostic = {0};
    sulfur_obj_configuration load;
    sulfur_obj_configuration_default(&load);
    load.load_materials = !geometry_only;
    const sulfur_model_configuration adapter = {.obj = &load};
    const sulfur_scene_document_configuration options = {.model = &adapter};
    sulfur_status status = sulfur_scene_document_load_location(path, geometry_only ? &options : NULL,
        &diagnostic, &page->document);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s:%zu: %s (%s)\n", diagnostic.source, diagnostic.line, diagnostic.reason,
            sulfur_status_string(status));
        return status;
    }
    const sulfur_scene_asset *asset = sulfur_scene_document_get_scene(page->document);
    size_t vertices = 0, indices = 0, sections = 0, materials = 0, images = 0;
    for (uint32_t i = 0; i < asset->mesh_count; ++i) {
        const sulfur_mesh_asset *mesh = &asset->meshes[i].geometry;
        vertices += mesh->vertex_count;
        indices += mesh->index_count;
        sections += mesh->section_count;
        materials += mesh->material_count;
        images += mesh->image_count;
    }
    printf("%s: %zu vertices, %zu indices, %zu sections, %zu materials, %zu textures\n",
        path, vertices, indices, sections, materials, images);
    status = sulfur_scene_document_instance_create(page->document, &page->instance);
    sulfur_aabbd bounds;
    bool found;
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_scene_instance_visible_bounds(page->instance, &bounds, &found);
    page->radius = 1.f;
    if (status == SULFUR_STATUS_SUCCESS && found) {
        sulfur_scene_camera_pose frame = {.orientation = {.w = 1}, .vertical_fov = .86f};
        status = sulfur_scene_camera_frame(&frame, bounds, 900.f / 640.f);
        if (status == SULFUR_STATUS_SUCCESS) {
            page->center = frame.pivot;
            page->radius = (float)fmax(.001, .5 * sulfur_vec3d_length(sulfur_vec3d_sub(bounds.max, bounds.min)));
        }
    }
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_graphics_scene_renderer_create(graphics, page->instance, &page->renderer);
    if (status == SULFUR_STATUS_SUCCESS)
        status = sulfur_graphics_scene_renderer_prepare(page->renderer, SULFUR_DEFORMATION_AUTO);
    return status;
}

static double seconds(void)
{
    struct timespec now;
    return sulfur_monotonic_time(&now) == 0 ? (double)now.tv_sec + now.tv_nsec * 1e-9 : 0;
}

int main(int argc, char **argv)
{
    const char *path = NULL;
    size_t limit = 0;
    bool headless = false, textures_disabled = false, geometry_only = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i],"--headless") == 0) {
            headless = true;
        } else if (strcmp(argv[i],"--without-maps") == 0) {
            textures_disabled = true;
        } else if (strcmp(argv[i], "--geometry-only") == 0) {
            geometry_only = true;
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
    const char *directory = getenv(path == NULL ? "BUILD_WORKSPACE_DIRECTORY" : "BUILD_WORKING_DIRECTORY");
    if (directory != NULL && chdir(directory) != 0) return EXIT_FAILURE;
    if (path == NULL) path = "examples/graphics/sample.obj";
    obj_page pages[2] = {0};
    sulfur_visual *arrows[2] = {0};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_window_context *windows = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *offscreen = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_event_subscription input_subscription;
    viewer state = {.yaw = -.34f, .pitch = .26f, .zoom = 1.f, .textures_disabled = textures_disabled,
        .page = geometry_only};
    if (status == SULFUR_STATUS_SUCCESS)
        status = headless ? sulfur_graphics_context_create(&graphics) : sulfur_window_context_create(&windows);
    sulfur_window_configuration window_config;
    sulfur_window_configuration_default(&window_config);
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
    if (status == SULFUR_STATUS_SUCCESS)
        status = load_page(path, geometry_only, graphics, &pages[state.page]);
    sulfur_window_information info;
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        status = sulfur_window_get_information(state.window, &info);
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
            const sulfur_ui_configuration settings = {.events = events, .loop = loop, .input = state.input,
                .graphics = graphics, .context_id = 1, .window_id = state.window_id,
                .width = info.logical_width, .height = info.logical_height};
            input_status = sulfur_ui_context_create(&settings, &state.ui);
        }
        if (input_status == SULFUR_STATUS_SUCCESS) input_status = sulfur_ui_set_theme(state.ui, SULFUR_UI_THEME_DARK);
        for (unsigned i = 0; i < 2 && input_status == SULFUR_STATUS_SUCCESS; ++i) {
            input_status = sulfur_ui_button_create(state.ui, &state.arrows[i]);
            if (input_status == SULFUR_STATUS_SUCCESS)
                input_status = gallery_arrow_button(state.arrows[i], i == 0, &arrows[i]);
            if (input_status == SULFUR_STATUS_SUCCESS)
                input_status = sulfur_ui_button_set_bounds(state.arrows[i], (sulfur_ui_rect){12 + 45 * i, 12, 40, 38});
            if (input_status == SULFUR_STATUS_SUCCESS)
                input_status = sulfur_ui_control_set_accessibility(sulfur_ui_button_control(state.arrows[i]),
                    i == 0 ? "Previous demonstration" : "Next demonstration", NULL);
        }
        if (input_status == SULFUR_STATUS_SUCCESS)
            input_status = sulfur_event_on(events, &sulfur_ui_event_type, 0, change_page, &state, &input_subscription);
        if (input_status == SULFUR_STATUS_SUCCESS) {
            puts("Drag to orbit. Scroll to zoom. R resets, P switches projection, L switches lighting, T toggles maps, Esc closes.");
        } else {
            fprintf(stderr, "Viewer input unavailable: %s\n", sulfur_status_string(input_status));
            status = input_status;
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
            obj_page *page = &pages[state.page];
            if (page->document == NULL) status = load_page(path, state.page != 0, graphics, page);
            bool presented = false;
            if (status == SULFUR_STATUS_SUCCESS) status = draw_model(offscreen, page, &state, &presented);
            frames += presented;
        }
    }
    if (attached) {
        (void)sulfur_window_detach_event_loop(windows);
    }
    sulfur_graphics_target_destroy(offscreen);
    sulfur_window_destroy(state.window);
    sulfur_ui_context_destroy(state.ui);
    for (unsigned i = 0; i < 2; ++i) sulfur_visual_destroy(arrows[i]);
    sulfur_input_context_destroy(state.input);
    if (loop != NULL) {
        sulfur_event_loop_destroy(loop);
    }
    if (events != NULL) {
        sulfur_event_context_destroy(events);
    }
    for (unsigned i = 0; i < 2; ++i) {
        if (pages[i].renderer != NULL) {
            const sulfur_status destroyed = sulfur_graphics_scene_renderer_destroy(pages[i].renderer);
            if (status == SULFUR_STATUS_SUCCESS) status = destroyed;
        }
        sulfur_scene_instance_destroy(pages[i].instance);
        sulfur_scene_document_destroy(pages[i].document);
    }
    sulfur_window_context_destroy(windows);
    if (headless && graphics != NULL) {
        const sulfur_status destroyed = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = destroyed;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "OBJ viewer: %s\n", sulfur_status_string(status));
    } else if (limit != 0) {
        printf("Rendered %zu OBJ frames %s\n", frames,headless ? "offscreen" : "in a native window");
    }
    return status == SULFUR_STATUS_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
}
