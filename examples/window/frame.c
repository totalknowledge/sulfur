#define _POSIX_C_SOURCE 200809L

#include "examples/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <stdio.h>
#include <time.h>

int main(int argc, char **argv)
{
    uint32_t frames;
    if (!sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: frame [--frames N]\n", stderr);
        return 2;
    }
    sulfur_window_context *context = NULL;
    sulfur_window *window = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur Graphics frame";
    config.width = 800U;
    config.height = 520U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &window);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("GR-001 frame example: close the window to exit.");
    }
    const struct timespec delay = {.tv_nsec = 16000000L};
    uint32_t tick = 0U;
    uint32_t presented = 0U;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(window) &&
        (frames == 0U || presented < frames)) {
        status = sulfur_window_poll_events(context);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        sulfur_graphics_target *target = NULL;
        status = sulfur_window_frame_begin(window, &target);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        float phase = (float)(tick % 240U) / 239.0f;
        if ((tick / 240U) % 2U != 0U) {
            phase = 1.0f - phase;
        }
        sulfur_graphics_color color = {
            .red = 0.10f + 0.70f * phase,
            .green = 0.35f + 0.25f * (1.0f - phase),
            .blue = 0.80f - 0.65f * phase,
            .alpha = 1.0f,
        };
        status = sulfur_graphics_clear(target, color);
        if (status == SULFUR_STATUS_SUCCESS) {
            char label[80];
            snprintf(label, sizeof(label), "Vulkan frame %u", tick + 1U);
            status = sulfur_graphics_draw_text(target, label, 32, 46, 25, 0,
                (sulfur_graphics_color){.05f, .07f, .14f, 1});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_window_frame_end(window);
            presented += status == SULFUR_STATUS_SUCCESS;
        }
        ++tick;
        (void)nanosleep(&delay, NULL);
    }
    sulfur_window_destroy(window);
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Frame example failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
