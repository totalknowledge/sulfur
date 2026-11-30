#include "examples/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <stdio.h>

int main(int argc, char **argv)
{
    uint32_t frames;
    if (!sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: borderless [--frames N]\n", stderr);
        return 2;
    }
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur borderless window";
    config.decorated = false;
    config.width = 720U;
    config.height = 420U;
    config.min_width = 400U;
    config.min_height = 280U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    uint32_t presented = 0U;
    sulfur_window_info previous = {0};
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) &&
        (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        sulfur_window_info info;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_get_info(window, &info);
        }
        if (status != SULFUR_STATUS_SUCCESS || sulfur_window_should_close(window)) {
            break;
        }
        if (info.minimized || (frames == 0U && presented != 0U && info.logical_width == previous.logical_width &&
            info.logical_height == previous.logical_height && info.display_scale == previous.display_scale)) {
            status = sulfur_window_wait_events(context);
            continue;
        }
        sulfur_graphics_target *target = NULL;
        status = sulfur_window_frame_begin(window, &target);
        if (status == SULFUR_STATUS_SUCCESS) {
            const float width = (float)info.logical_width, height = (float)info.logical_height;
            status = sulfur_graphics_clear(target, (sulfur_graphics_color){.055f, .092f, .16f, 1});
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_fill_rect(target, 0, 0, width, 7, (sulfur_graphics_color){.37f, .83f, .72f, 1});
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_draw_text(target, "Borderless window", 24, height * .35f, 28,
                    width - 48.f, (sulfur_graphics_color){.93f, .97f, 1, 1});
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_draw_text(target, "Use your compositor's window menu to move or close it.",
                    24, height * .35f + 38.f, 16, width - 48.f, (sulfur_graphics_color){.72f, .83f, .94f, 1});
            }
            const sulfur_status end = sulfur_window_frame_end(window);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                previous = info;
                ++presented;
            }
        }
    }
    sulfur_window_destroy(window);
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Borderless window failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
