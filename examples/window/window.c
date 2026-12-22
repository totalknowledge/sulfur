#include "examples/graphics/showcase.h"
#include <stdlib.h>

#include <sulfur/graphics.h>
#include <sulfur/input.h>
#include <sulfur/window.h>

#include <stdio.h>

typedef struct window_example {
    sulfur_window *window;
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

static const char *provider_name(const sulfur_window_information *info)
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

static sulfur_event_flow command(const void *payload, void *user)
{
    const sulfur_input_event *event = payload;
    window_example *example = user;
    sulfur_window_information info;
    if (event->kind != SULFUR_INPUT_TEXT_COMMITTED || event->text == NULL ||
        event->text[0] == '\0' || event->text[1] != '\0' ||
        sulfur_window_get_information(example->window, &info) != SULFUR_STATUS_SUCCESS ||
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
    return SULFUR_EVENT_STOP;
}

static sulfur_status draw_demo(void *state, const showcase_frame *frame)
{
    const window_example *example = state;
    const sulfur_window_information *info = &frame->window_info;
    sulfur_graphics_target *target = frame->target;
    const float width = (float)frame->width, height = (float)frame->height;
    sulfur_status status;
    const sulfur_graphics_color ink = {.89f, .94f, .99f, 1.0f};
    const sulfur_graphics_color accent = {.33f, .82f, .78f, 1.0f};
    const sulfur_graphics_color background = {.07f, .11f, .17f, 1.0f};
    char request[96], actual[120], size[128];
    (void)snprintf(request, sizeof(request), "Requested mode   %s", policy_name(frame->decoration));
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
    return status;
}


static sulfur_status open_demo(const showcase_frame *frame, unsigned mode, void **state)
{
    (void)mode;
    window_example *example = calloc(1, sizeof(*example));
    *state = example;
    if (example == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    example->window = frame->window;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status close_demo(void *state)
{
    free(state);
    return SULFUR_STATUS_SUCCESS;
}

const showcase_demo showcase_window = {
    .open = open_demo, .draw = draw_demo, .close = close_demo, .input = command,
};
