#include "examples/visual_example.h"

#include <sulfur/graphics.h>
#include <sulfur/window.h>

#include <stdio.h>

static sulfur_status draw_pane(sulfur_pane *pane, const char *label, sulfur_graphics_color color)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_pane_frame_begin(pane, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_clear(target, color);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, label, 20, 26, 18, 0,
            (sulfur_graphics_color){.92f, .98f, 1, 1});
    }
    const sulfur_status end = sulfur_pane_frame_end(pane);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

static sulfur_status draw_window(sulfur_window *window, sulfur_pane *pane, sulfur_pane *overlay, const sulfur_window_info *info)
{
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_window_frame_begin(window, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_graphics_color background = pane != NULL ?
        (sulfur_graphics_color){.05f, .15f, .27f, 1} : (sulfur_graphics_color){.22f, .08f, .26f, 1};
    status = sulfur_graphics_clear(target, background);
    char label[100];
    snprintf(label, sizeof(label), "%s window   %u × %u", pane != NULL ? "Primary" : "Secondary",
        info->logical_width, info->logical_height);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_text(target, label, 28, 25, 22, (float)info->logical_width - 56.f,
            (sulfur_graphics_color){.92f, .96f, 1, 1});
    }
    if (status == SULFUR_STATUS_SUCCESS && pane != NULL) {
        status = draw_pane(pane, "Base pane at (64, 88)", (sulfur_graphics_color){.09f, .34f, .42f, 1});
    }
    if (status == SULFUR_STATUS_SUCCESS && overlay != NULL) {
        status = draw_pane(overlay, "Overlapping pane", (sulfur_graphics_color){.43f, .21f, .51f, 1});
    }
    const sulfur_status end = sulfur_window_frame_end(window);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

int main(int argc, char **argv)
{
    uint32_t frames;
    if (!sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: native [--frames N]\n", stderr);
        return 2;
    }
    sulfur_window_context *context = NULL;
    sulfur_window *windows[2] = {0};
    sulfur_pane *pane = NULL, *overlay = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    sulfur_window_config config;
    sulfur_window_config_default(&config);
    config.title = "Sulfur primary window";
    config.width = 850U;
    config.height = 540U;
    config.min_width = 480U;
    config.min_height = 300U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &config, &windows[0]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        config.title = "Sulfur secondary window";
        config.width = 560U;
        config.height = 360U;
        status = sulfur_window_create(context, &config, &windows[1]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_pane_config pane_config = {.bounds = {.x = 64, .y = 88, .width = 460, .height = 220},
            .stacking_order = 1, .visible = true};
        status = sulfur_pane_create(windows[0], &pane_config, &pane);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_pane_config overlay_config = {.bounds = {.x = 330, .y = 154, .width = 274, .height = 140},
            .stacking_order = 2, .visible = true};
        status = sulfur_pane_create(windows[0], &overlay_config, &overlay);
    }
    uint32_t presented[2] = {0};
    sulfur_window_info previous[2] = {0};
    while (status == SULFUR_STATUS_SUCCESS && (windows[0] != NULL || windows[1] != NULL)) {
        status = sulfur_window_poll_events(context);
        for (unsigned i = 0U; i < 2U && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (windows[i] == NULL) {
                continue;
            }
            if (sulfur_window_should_close(windows[i]) || (frames != 0U && presented[i] == frames)) {
                sulfur_window_destroy(windows[i]);
                windows[i] = NULL;
                continue;
            }
            sulfur_window_info info;
            status = sulfur_window_get_info(windows[i], &info);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            if (info.minimized) {
                continue;
            }
            if (presented[i] == 0U || frames != 0U || info.logical_width != previous[i].logical_width ||
                info.logical_height != previous[i].logical_height || info.display_scale != previous[i].display_scale) {
                status = draw_window(windows[i], i == 0U ? pane : NULL, i == 0U ? overlay : NULL, &info);
                if (status == SULFUR_STATUS_SUCCESS) {
                    previous[i] = info;
                    ++presented[i];
                }
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && frames == 0U && (windows[0] != NULL || windows[1] != NULL)) {
            status = sulfur_window_wait_events(context);
        }
    }
    sulfur_window_destroy(windows[0]);
    sulfur_window_destroy(windows[1]);
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Window example failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
