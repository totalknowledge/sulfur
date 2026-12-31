#define _POSIX_C_SOURCE 200809L

#include "platform/platform_internal.h"
#ifndef _WIN32
#include <unistd.h>
#endif
#include "tests/integration/visual_example.h"

#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct gallery {
    sulfur_window *window;
    sulfur_ui_context *ui;
    sulfur_ui_button *theme;
    bool dark;
    bool redraw;
    sulfur_graphics_font *fonts[2];
    size_t font_count;
    bool localized;
} gallery;

static sulfur_event_flow window_changed(const void *payload, void *user)
{
    const sulfur_window_event *event = payload;
    gallery *demo = user;
    if (event->window == demo->window) {
        demo->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow change_theme(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    gallery *demo = user;
    if (event->kind == SULFUR_UI_ACTIVATED && event->control_id ==
        sulfur_ui_control_id(sulfur_ui_button_control(demo->theme))) {
        demo->dark = !demo->dark;
        if (demo->localized && demo->font_count == 2) {
            sulfur_graphics_font *first = demo->fonts[0];
            demo->fonts[0] = demo->fonts[1];
            demo->fonts[1] = first;
        }
        if (demo->localized && sulfur_ui_set_text_preferences(demo->ui, demo->fonts, demo->font_count, demo->dark)
            != SULFUR_STATUS_SUCCESS) return SULFUR_EVENT_CONTINUE;
        (void)sulfur_ui_set_theme(demo->ui, demo->dark ? SULFUR_UI_THEME_DARK : SULFUR_UI_THEME_LIGHT);
        (void)sulfur_ui_button_set_text(demo->theme, demo->dark ? "Light theme" : "Dark theme");
    }
    return SULFUR_EVENT_CONTINUE;
}

sulfur_status sulfur_ui_example_asset(const char *file, char *path, size_t capacity)
{
    char executable[4096];
#ifdef _WIN32
    DWORD executable_length = GetModuleFileNameA(NULL, executable, sizeof(executable));
#else
    ssize_t executable_length = readlink("/proc/self/exe", executable, sizeof(executable) - 1U);
#endif
    const char *runfiles = getenv("RUNFILES_DIR");
    const char *workspace = getenv("BUILD_WORKSPACE_DIRECTORY");
    if (executable_length > 0 && (size_t)executable_length < sizeof(executable) - 1U) {
        executable[executable_length] = '\0';
    } else {
        executable[0] = '\0';
    }
    const char *roots[] = {runfiles, executable, workspace, "."};
    const char *formats[] = {
        "%s/_main/examples/ui/%s", "%s.runfiles/_main/examples/ui/%s",
        "%s/examples/ui/%s", "%s/examples/ui/%s",
    };
    for (size_t i = 0U; i < sizeof(roots) / sizeof(roots[0]); ++i) {
        if (roots[i] == NULL || roots[i][0] == '\0') {
            continue;
        }
        int length = snprintf(path, capacity, formats[i], roots[i], file);
        if (length >= 0 && (size_t)length < capacity && access(path, R_OK) == 0) {
            return SULFUR_STATUS_SUCCESS;
        }
    }
    fprintf(stderr, "Could not find the UI example asset %s in the Bazel runfiles or workspace.\n", file);
    return SULFUR_STATUS_INITIALIZATION_FAILED;
}

sulfur_status sulfur_ui_example_image(sulfur_image **image)
{
    return sulfur_image_decode_data_uri(
        "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAABgAAAASCAIAAADOjonJAAAAUUlEQVR4nGPQbjlOI"
        "dIsDwIiBqqYQqlBcFNINuj/RW9kNMgNAmKqGUS8WYQNIsYsZG2YiAGZQ7Yp6AbhMo"
        "ugKVgMwjSLGFOwG0QeGjWIjgYBANbxC5w2/f1BAAAAAElFTkSuQmCC", 24U, 24U * 18U, image);
}

sulfur_status sulfur_ui_example_label(sulfur_graphics_target *target, const char *text,
    float x, float baseline, float size, bool dark)
{
    sulfur_graphics_color color = dark
        ? (sulfur_graphics_color){.86f, .90f, .96f, 1}
        : (sulfur_graphics_color){.12f, .19f, .28f, 1};
    return sulfur_graphics_draw_text(target, text, x, baseline, size, FLT_MAX, color);
}

sulfur_status sulfur_ui_example_dispatch(sulfur_event_loop *loop, sulfur_event_context *events)
{
    size_t pending = 0U;
    sulfur_status status;
    do {
        status = sulfur_event_loop_dispatch(loop, 0U, NULL);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_event_pending(events, &pending, NULL);
        }
    } while (status == SULFUR_STATUS_SUCCESS && pending > 0U);
    return status;
}

sulfur_status sulfur_ui_example_open(const char *title, uint32_t width, uint32_t height,
    sulfur_event_loop *loop, sulfur_window_context **windows, sulfur_window **window,
    sulfur_input_context **input, sulfur_graphics_context **graphics)
{
    sulfur_status status = sulfur_window_context_create(windows);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_attach_event_loop(*windows, loop);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_input_context_create(input);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_attach_input(*windows, *input);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_configuration config;
        sulfur_window_configuration_default(&config);
        config.title = title;
        config.width = config.min_width = width;
        config.height = config.min_height = height;
        status = sulfur_window_create(*windows, &config, window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_get_graphics(*windows, graphics);
    }
    return status;
}

typedef struct backdrop {
    const char *title;
    const gallery *demo;
    sulfur_status (*labels)(sulfur_graphics_target *, bool, void *);
    void *user;
} backdrop;

/* The labels show the theme and what the controls last reported, which only change along with the
   controls, so the interface's own redraws keep them current. */
static sulfur_status draw_backdrop(sulfur_ui_context *ui, sulfur_graphics_target *target, float scale, void *user)
{
    (void)ui;
    (void)scale;
    const backdrop *behind = user;
    sulfur_status status = sulfur_ui_example_label(target, behind->title, 24, 43, 24, behind->demo->dark);
    return status == SULFUR_STATUS_SUCCESS ? behind->labels(target, behind->demo->dark, behind->user) : status;
}

int sulfur_ui_example_run(int argc, char **argv, const char *title, uint32_t width, uint32_t height,
    sulfur_status (*setup)(sulfur_ui_context *, sulfur_graphics_context *, sulfur_event_context *, void *),
    sulfur_status (*labels)(sulfur_graphics_target *, bool, void *), void *user)
{
    const bool headless = argc == 2 && strcmp(argv[1], "--headless") == 0;
    uint32_t limit = 0U;
    if (!headless && !sulfur_example_frame_options(argc, argv, &limit)) {
        fputs("Usage: example [--headless | --window | --once | --frames N]\n", stderr);
        return 1;
    }

    gallery demo = {.redraw = true, .localized = strcmp(title, "Sulfur Buttons") == 0};
    sulfur_event_subscription subscription = 0U;
    sulfur_window_context *windows = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *offscreen = NULL;
    sulfur_pane *pane = NULL;
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_window_information info = {.logical_width = width, .logical_height = height, .display_scale = 1};
    const char *stage = "starting the event loop";
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_create(events, NULL, &loop);
    }
    if (status == SULFUR_STATUS_SUCCESS && headless) {
        stage = "creating an offscreen Vulkan target";
        status = sulfur_graphics_context_create(&graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_offscreen_target_create(graphics, width, height, &offscreen);
        }
    } else if (status == SULFUR_STATUS_SUCCESS) {
        stage = "opening the window";
        status = sulfur_ui_example_open(title, width, height, loop, &windows,
                                        &demo.window, &input, &graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_default_pane(demo.window, &pane);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_information(demo.window, &info);
        }
    }
    uint32_t region_width = info.logical_width;
    uint32_t region_height = info.logical_height;
    if (status == SULFUR_STATUS_SUCCESS) {
        stage = "creating the controls";
        const sulfur_ui_configuration config = {
            .events = events, .loop = loop, .input = input, .graphics = graphics,
            .context_id = 1U, .window_id = info.id, .width = region_width, .height = region_height,
        };
        status = sulfur_ui_context_create(&config, &demo.ui);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_create(demo.ui, &demo.theme);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_text(demo.theme, "Dark theme");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_bounds(demo.theme, (sulfur_ui_rect){width - 136, 19, 112, 36});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_ui_event_type, 0, change_theme, &demo, &subscription);
    }
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        status = sulfur_event_on(events, &sulfur_window_event_type, 0, window_changed, &demo, &subscription);
    }
    if (status == SULFUR_STATUS_SUCCESS && demo.localized) {
        stage = "loading the gallery";
        const char *paths[] = {getenv("SULFUR_UI_FONT"), getenv("SULFUR_UI_FALLBACK")};
        for (size_t i = 0; i < 2; ++i) {
            if (!paths[i]) continue;
            status = sulfur_graphics_font_load(graphics, paths[i], &demo.fonts[demo.font_count]);
            if (status != SULFUR_STATUS_SUCCESS) break;
            ++demo.font_count;
        }
        if (status == SULFUR_STATUS_SUCCESS && demo.font_count)
            status = sulfur_ui_set_text_preferences(demo.ui, demo.fonts, demo.font_count, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = setup(demo.ui, graphics, events, user);
    }
    backdrop behind = {.title = title, .demo = &demo, .labels = labels, .user = user};
    size_t rendered = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(demo.window)) {
        if (!headless) {
            stage = "reading the window state";
            status = sulfur_window_get_information(demo.window, &info);
        }
        if (status == SULFUR_STATUS_SUCCESS && !info.minimized && info.logical_width > 0U &&
            info.logical_height > 0U && (limit != 0U || demo.redraw || sulfur_ui_is_dirty(demo.ui))) {
            stage = "setting the gallery region";
            if (region_width != info.logical_width || region_height != info.logical_height) {
                region_width = info.logical_width;
                region_height = info.logical_height;
                status = sulfur_ui_set_region(demo.ui, info.id, 0, 0, region_width, region_height);
            }
            sulfur_graphics_target *target = offscreen;
            if (status == SULFUR_STATUS_SUCCESS) {
                stage = "beginning the window frame";
                status = headless ? sulfur_graphics_begin(target, region_width, region_height, 1U)
                                  : sulfur_window_frame_begin(demo.window, &target);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                stage = "drawing the gallery";
                sulfur_graphics_color background = demo.dark
                    ? (sulfur_graphics_color){.08f, .10f, .15f, 1}
                    : (sulfur_graphics_color){.94f, .96f, .98f, 1};
                if (!headless) {
                    status = sulfur_pane_set_appearance(pane, &(sulfur_pane_appearance){
                        .background = background, .opacity = 1});
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = sulfur_ui_render_pane(demo.ui, pane, draw_backdrop, &behind, NULL);
                    }
                } else {
                    /* An offscreen target has no pane to reuse, so the headless check draws by hand. */
                    status = sulfur_graphics_clear(target, background);
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = draw_backdrop(demo.ui, target, 1, &behind);
                    }
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = sulfur_ui_render(demo.ui, target, 1);
                    }
                }
                sulfur_status end = headless ? sulfur_graphics_end(target) : sulfur_window_frame_end(demo.window);
                if (status == SULFUR_STATUS_SUCCESS) {
                    stage = "presenting the window frame";
                    status = end;
                }
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                ++rendered;
                demo.redraw = false;
            }
            if (headless && status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_target_wait(offscreen);
            }
            if (headless || (limit != 0U && rendered >= limit)) {
                break;
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            stage = "waiting for window events";
            status = limit != 0U && !info.minimized ? sulfur_event_loop_poll(loop) : sulfur_event_loop_wait(loop);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            stage = "dispatching window events";
            status = sulfur_ui_example_dispatch(loop, events);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            stage = "handling UI input";
            status = sulfur_ui_last_error(demo.ui);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        printf("%s: %zu %s frame%s at %.1fx\n", title, rendered,
            headless ? "offscreen" : "window", rendered == 1U ? "" : "s", info.display_scale);
    }
    sulfur_window_destroy(demo.window);
    sulfur_graphics_target_destroy(offscreen);
    sulfur_ui_context_destroy(demo.ui);
    while (demo.font_count) {
        sulfur_status released = sulfur_graphics_font_destroy(demo.fonts[--demo.font_count]);
        if (status == SULFUR_STATUS_SUCCESS) status = released;
    }
    sulfur_window_context_destroy(windows);
    if (headless && graphics != NULL) {
        sulfur_status released = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            stage = "releasing Vulkan resources";
            status = released;
        }
    }
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s failed while %s: %s.\n", title, stage, sulfur_status_string(status));
    }
    return status == SULFUR_STATUS_SUCCESS ? 0 : 1;
}

static sulfur_status draw_layout(sulfur_pane *pane, sulfur_graphics_target *target)
{
    sulfur_status status = sulfur_pane_draw_background(pane, target);
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < sulfur_pane_child_count(pane); ++i) {
        sulfur_pane_child child;
        status = sulfur_pane_get_child(pane, i, &child);
        if (status == SULFUR_STATUS_SUCCESS && child.pane != NULL) status = draw_layout(child.pane, target);
    }
    return status;
}

int sulfur_ui_example_run_layout(int argc, char **argv, const char *title,
    sulfur_status (*setup)(sulfur_ui_context *, sulfur_event_context *, sulfur_pane *, void *), void *user)
{
    bool headless = argc > 1 && strcmp(argv[1], "--headless") == 0;
    if (headless) {
        --argc;
        ++argv;
    }
    uint32_t limit = 0U;
    if (!sulfur_example_frame_options(argc, argv, &limit)) {
        fputs("Use [--headless] [--frames N]\n", stderr);
        return 2;
    }
    enum { width = 960, height = 700 };
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_window *window = NULL;
    sulfur_ui_context *ui = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *offscreen = NULL;
    sulfur_pane *root = NULL;
    sulfur_window_information info = {.logical_width = width, .logical_height = height, .display_scale = 1.0};
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_create(events, NULL, &loop);
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        status = sulfur_ui_example_open(title, width, height, loop, &windows, &window, &input, &graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_information(window, &info);
    }
    if (status == SULFUR_STATUS_SUCCESS && headless) {
        status = sulfur_graphics_context_create(&graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_offscreen_target_create(graphics, width, height, &offscreen);
        }
        if (limit == 0U) limit = 1U;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_context_create(&(sulfur_ui_configuration){
            .events = events, .loop = loop, .input = input, .graphics = graphics, .context_id = 1U,
            .window_id = info.id, .width = info.logical_width, .height = info.logical_height,
        }, &ui);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_set_theme(ui, SULFUR_UI_THEME_DARK);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_create_detached(&root);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_layout(root, &(sulfur_pane_layout){
            .mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_STRETCH_X,
            .gap = 10.0, .padding = {18.0, 14.0, 18.0, 14.0},
        });
    }
    const sulfur_graphics_color background = {0.065f, 0.095f, 0.12f, 1.0f};
    sulfur_pane *pane = NULL;
    if (status == SULFUR_STATUS_SUCCESS && !headless) status = sulfur_window_get_default_pane(window, &pane);
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        status = sulfur_pane_set_appearance(pane, &(sulfur_pane_appearance){.background = background, .opacity = 1});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = setup(ui, events, root, user);
    uint32_t frames = 0U, arranged_width = 0U, arranged_height = 0U;
    while (status == SULFUR_STATUS_SUCCESS && (headless || !sulfur_window_should_close(window))) {
        if (!headless) status = sulfur_window_get_information(window, &info);
        if (status != SULFUR_STATUS_SUCCESS) break;
        bool resized = info.logical_width != arranged_width || info.logical_height != arranged_height;
        if (resized) {
            arranged_width = info.logical_width;
            arranged_height = info.logical_height;
            status = sulfur_pane_arrange(root, (sulfur_layout_rect){0, 0, arranged_width, arranged_height});
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_ui_set_region(ui, info.id, 0, 0, arranged_width, arranged_height);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && !info.minimized && (limit != 0U || resized || sulfur_ui_is_dirty(ui))) {
            sulfur_graphics_target *target = offscreen;
            status = headless ? sulfur_graphics_begin(target, width, height, 1) : sulfur_window_frame_begin(window, &target);
            if (status != SULFUR_STATUS_SUCCESS) break;
            if (!headless) {
                status = sulfur_ui_render_pane(ui, pane, NULL, NULL, NULL);
            } else {
                /* An offscreen target has no pane to reuse, so the headless check draws by hand. */
                status = sulfur_graphics_clear(target, background);
                if (status == SULFUR_STATUS_SUCCESS) status = draw_layout(root, target);
                if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_render(ui, target, 1);
            }
            sulfur_status end = headless ? sulfur_graphics_end(target) : sulfur_window_frame_end(window);
            if (status == SULFUR_STATUS_SUCCESS) status = end;
            if (++frames == limit) break;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = limit != 0U && !info.minimized ? sulfur_event_loop_poll(loop) : sulfur_event_loop_wait(loop);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_dispatch(loop, 0, NULL);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_last_error(ui);
    }
    if (headless && status == SULFUR_STATUS_SUCCESS) {
        size_t bytes = (size_t)width * height * 4U;
        uint8_t *pixels = malloc(bytes);
        status = pixels == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : sulfur_graphics_target_read_rgba8(offscreen, pixels, bytes);
        if (status == SULFUR_STATUS_SUCCESS) {
            size_t changed = 0U;
            for (size_t i = 4U; i < bytes; i += 4U) {
                changed += memcmp(pixels, pixels + i, 3U) != 0;
            }
            if (changed < 1000U) status = SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        free(pixels);
    }
    sulfur_ui_context_destroy(ui);
    sulfur_pane_destroy(root);
    sulfur_graphics_target_destroy(offscreen);
    sulfur_status cleanup = headless ? sulfur_graphics_context_destroy(graphics) : sulfur_window_context_destroy_checked(windows);
    if (status == SULFUR_STATUS_SUCCESS) status = cleanup;
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "%s failed: %s\n", title, sulfur_status_string(status));
        return 1;
    }
    printf("%s rendered %u %s frames\n", title, frames, headless ? "offscreen" : "window");
    return 0;
}
