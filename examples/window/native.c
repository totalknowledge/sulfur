#include <sulfur/window.h>
#include "window/window_internal.h"

#include <stdio.h>

int main(void)
{
    sulfur_window_context *context = NULL;
    sulfur_window *primary = NULL;
    sulfur_window *secondary = NULL;
    sulfur_pane *left = NULL;
    sulfur_pane *overlay = NULL;
    sulfur_pane *duplicate = NULL;
    sulfur_status status = sulfur_window_context_create(&context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Wayland context: %s\n", sulfur_status_string(status));
        return 1;
    }
    status = sulfur_window_create(context, NULL, &primary);
    sulfur_window_config custom;
    sulfur_window_config_default(&custom);
    custom.title = "Sulfur second window";
    custom.width = 800U;
    custom.height = 600U;
    custom.min_width = 400U;
    custom.min_height = 300U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_create(context, &custom, &secondary);
    }
    sulfur_pane_config partial = {
        .bounds = {.x = 40, .y = 40, .width = 400U, .height = 300U},
        .stacking_order = 1,
        .visible = true,
    };
    sulfur_pane_config full = {
        .bounds = {.width = 1280U, .height = 720U},
        .stacking_order = 2,
        .visible = true,
    };
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(primary, &partial, &left);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(primary, &full, &overlay);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create(primary, &full, &duplicate);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_window_rect moved = {.x = 80, .y = 60, .width = 500U, .height = 350U};
        status = sulfur_pane_set_bounds(left, &moved);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_stacking_order(overlay, 4);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_wayland_present_solid(primary, 25U, 70U, 120U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_wayland_present_solid(secondary, 80U, 35U, 90U);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        puts("Close both windows to exit. Resize either window to observe its default pane.");
    }
    while (status == SULFUR_STATUS_SUCCESS && (primary != NULL || secondary != NULL)) {
        status = sulfur_window_wait_events(context);
        if (status != SULFUR_STATUS_SUCCESS) {
            break;
        }
        if (primary != NULL && sulfur_window_should_close(primary)) {
            sulfur_window_destroy(primary);
            primary = NULL;
        }
        if (secondary != NULL && sulfur_window_should_close(secondary)) {
            sulfur_window_destroy(secondary);
            secondary = NULL;
        }
        if (primary != NULL) {
            sulfur_window_info info;
            sulfur_pane *default_pane = NULL;
            sulfur_pane_info pane_info;
            if (sulfur_window_get_info(primary, &info) != SULFUR_STATUS_SUCCESS ||
                sulfur_window_get_default_pane(primary, &default_pane) != SULFUR_STATUS_SUCCESS ||
                sulfur_pane_get_info(default_pane, &pane_info) != SULFUR_STATUS_SUCCESS) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
                break;
            }
            if (info.logical_width != pane_info.bounds.width ||
                info.logical_height != pane_info.bounds.height) {
                status = SULFUR_STATUS_INITIALIZATION_FAILED;
                break;
            }
        }
    }
    sulfur_window_destroy(primary);
    sulfur_window_destroy(secondary);
    sulfur_window_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Window example failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    return 0;
}
