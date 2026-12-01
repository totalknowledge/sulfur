#include "tests/integration/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/input.h>
#include <sulfur/window.h>

#include <stdio.h>

typedef struct window_example {
    sulfur_window *window;
    bool redraw;
    const char *message;
} window_example;

static const char *policy_name(sulfur_window_decoration_mode mode)
{
    switch (mode) {
    case SULFUR_WINDOW_DECORATION_AUTO: return "Automatic";
    case SULFUR_WINDOW_DECORATION_LIBDECOR: return "Native";
    case SULFUR_WINDOW_DECORATION_SULFUR: return "Sulfur";
    case SULFUR_WINDOW_DECORATION_NONE: return "Borderless";
    }
    return "Unknown";
}

static const char *provider_name(const sulfur_window_info *info)
{
    switch (info->decoration_provider) {
    case SULFUR_WINDOW_DECORATION_PROVIDER_NONE: return "Borderless";
    case SULFUR_WINDOW_DECORATION_PROVIDER_COMPOSITOR: return "Compositor";
    case SULFUR_WINDOW_DECORATION_PROVIDER_LIBDECOR: return "libdecor client decoration";
    case SULFUR_WINDOW_DECORATION_PROVIDER_SULFUR: return "Sulfur Vulkan decoration";
    case SULFUR_WINDOW_DECORATION_PROVIDER_UNKNOWN:
        return info->decoration_mode == SULFUR_WINDOW_DECORATION_LIBDECOR
            ? "libdecor managed (provider unconfirmed)" : "Unconfirmed";
    }
    return "Unconfirmed";
}

static void usage(FILE *stream)
{
    fputs("Usage: window [--borderless | --native | --sulfur] [--frames N]\n"
          "  --borderless  Request a window with no decorations\n"
          "  --native      Request platform-native decorations (libdecor on Wayland)\n"
          "  --sulfur      Request Sulfur's Vulkan-rendered decorations\n"
          "  --frames N    Present N Vulkan frames and exit\n"
          "  --help        Show this help\n", stream);
}

static bool options(int argc, char **argv, sulfur_window_config *config, uint32_t *frames)
{
    for (int i = 1; i < argc; ++i) {
        sulfur_window_decoration_mode mode = SULFUR_WINDOW_DECORATION_AUTO;
        if (strcmp(argv[i], "--borderless") == 0) {
            mode = SULFUR_WINDOW_DECORATION_NONE;
        } else if (strcmp(argv[i], "--native") == 0) {
            mode = SULFUR_WINDOW_DECORATION_LIBDECOR;
        } else if (strcmp(argv[i], "--sulfur") == 0) {
            mode = SULFUR_WINDOW_DECORATION_SULFUR;
        } else if (strcmp(argv[i], "--frames") == 0) {
            if (*frames != 0U || ++i == argc || !sulfur_example_parse_frames(argv[i], frames)) {
                return false;
            }
            continue;
        } else if (strcmp(argv[i], "--once") == 0 && *frames == 0U) {
            *frames = 1U;
            continue;
        } else if (strcmp(argv[i], "--window") == 0) {
            continue;
        } else {
            return false;
        }
        if (config->decoration_mode != SULFUR_WINDOW_DECORATION_AUTO) {
            return false;
        }
        config->decoration_mode = mode;
    }
    return true;
}

static sulfur_event_flow window_changed(const void *payload, void *user)
{
    const sulfur_window_event *event = payload;
    window_example *example = user;
    if (event->window == example->window) {
        example->redraw = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow command(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    window_example *example = user;
    sulfur_window_info info;
    if (event->kind != SULFUR_INPUT_TEXT_COMMITTED || event->text == NULL ||
        event->text[0] == '\0' || event->text[1] != '\0' ||
        sulfur_window_get_info(example->window, &info) != SULFUR_STATUS_SUCCESS ||
        event->window_id != info.id) {
        return SULFUR_EVENT_CONTINUE;
    }
    sulfur_status status;
    switch (event->text[0]) {
    case 'f': case 'F': status = sulfur_window_set_fullscreen(example->window, !info.fullscreen); break;
    case 'm': case 'M': status = sulfur_window_set_maximized(example->window, !info.maximized); break;
    case 'n': case 'N': status = sulfur_window_request_minimize(example->window); break;
    case 'q': case 'Q': status = sulfur_window_request_close(example->window); break;
    default: return SULFUR_EVENT_CONTINUE;
    }
    example->message = status == SULFUR_STATUS_SUCCESS ? NULL : sulfur_status_string(status);
    example->redraw = true;
    return SULFUR_EVENT_STOP;
}

static sulfur_status draw(window_example *example, sulfur_window_decoration_mode requested,
    const sulfur_window_info *info)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_window_frame_begin(example->window, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    float width = (float)info->logical_width;
    float height = (float)info->logical_height;
    const sulfur_graphics_color ink = {.89f, .94f, .99f, 1.0f};
    const sulfur_graphics_color accent = {.33f, .82f, .78f, 1.0f};
    const sulfur_graphics_color background = {.07f, .11f, .17f, 1.0f};
    char request[96], actual[120], size[128];
    (void)snprintf(request, sizeof(request), "Requested mode   %s", policy_name(requested));
    (void)snprintf(actual, sizeof(actual), "Actual decoration   %s", provider_name(info));
    (void)snprintf(size, sizeof(size), "Content  %u x %u   |   Framebuffer  %u x %u   |   %.1fx",
        info->logical_width, info->logical_height, info->framebuffer_width, info->framebuffer_height,
        info->display_scale);
    status = sulfur_graphics_clear(target, background);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, 0.0f, width, 0.0f, height);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rounded_rect(target, 24.0f, 90.0f, width - 48.0f, 132.0f,
            12.0f, (sulfur_graphics_color){.12f, .20f, .28f, 1.0f});
    }
    const struct { const char *text; float x, y, size; sulfur_graphics_color color; } labels[] = {
        {"Window decorations", 24.0f, 55.0f, 28.0f, ink},
        {request, 42.0f, 125.0f, 16.0f, ink},
        {actual, 42.0f, 160.0f, 19.0f, accent},
        {size, 42.0f, 194.0f, 14.0f, ink},
        {"M  Maximize / restore     F  Fullscreen     N  Minimize     Q  Close",
            24.0f, 264.0f, 15.0f, ink},
        {example->message, 24.0f, 297.0f, 15.0f, accent},
    };
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < sizeof(labels) / sizeof(labels[0]); ++i) {
        if (labels[i].text != NULL) {
            status = sulfur_graphics_draw_text(target, labels[i].text, labels[i].x, labels[i].y,
                labels[i].size, width - labels[i].x - 18.0f, labels[i].color);
        }
    }
    sulfur_status end = sulfur_window_frame_end(example->window);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

int main(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "--help") == 0) {
        usage(stdout);
        return 0;
    }
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur Window";
    config.width = 660U;
    config.height = 370U;
    config.min_width = 460U;
    config.min_height = 320U;
    uint32_t limit = 0U;
    if (!options(argc, argv, &config, &limit)) {
        usage(stderr);
        return 2;
    }

    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_window_context *context = NULL;
    sulfur_input_context *input = NULL;
    window_example example = {.redraw = true};
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_create(events, NULL, &loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_context_create(&context);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_attach_event_loop(context, loop);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_input_context_create(&input);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_attach_input(context, input);
    }
    int unavailable = 0;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &example.window);
        if (status == SULFUR_STATUS_UNSUPPORTED && config.decoration_mode == SULFUR_WINDOW_DECORATION_LIBDECOR) {
            fputs("Native decoration unavailable: libdecor or a usable decoration plugin is missing, "
                "or the compositor cannot support libdecor.\n", stderr);
            unavailable = 77;
        }
    }
    sulfur_event_subscription subscription;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_window_event_type, 0, window_changed, &example, &subscription);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_input_event_type, 0, command, &example, &subscription);
    }
    sulfur_window_info info = {0};
    uint32_t presented = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(example.window)) {
        status = sulfur_window_get_info(example.window, &info);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (presented == 0U) {
            printf("Requested %s, actual %s\n", policy_name(config.decoration_mode), provider_name(&info));
            bool overridden = (config.decoration_mode == SULFUR_WINDOW_DECORATION_SULFUR &&
                info.decoration_provider != SULFUR_WINDOW_DECORATION_PROVIDER_SULFUR) ||
                (config.decoration_mode == SULFUR_WINDOW_DECORATION_NONE &&
                info.decoration_provider != SULFUR_WINDOW_DECORATION_PROVIDER_NONE);
            if (overridden) {
                fprintf(stderr, "Compositor selected %s instead of the requested %s mode.\n",
                    provider_name(&info), policy_name(config.decoration_mode));
                example.message = "The compositor overrode the requested decoration mode.";
            }
        }
        if (!info.minimized && (example.redraw || limit != 0U)) {
            status = draw(&example, config.decoration_mode, &info);
            if (status != SULFUR_STATUS_SUCCESS || ++presented == limit) {
                break;
            }
            example.redraw = false;
        }
        status = limit == 0U || info.minimized ? sulfur_event_loop_wait(loop) : sulfur_event_loop_poll(loop);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_event_loop_dispatch(loop, 0U, NULL);
        }
    }
    sulfur_status cleanup = sulfur_window_context_destroy_checked(context);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = cleanup;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Window example failed: %s\n", sulfur_status_string(status));
        return unavailable != 0 ? unavailable : 1;
    }
    printf("Presented %u Vulkan frames\n", presented);
    return 0;
}
