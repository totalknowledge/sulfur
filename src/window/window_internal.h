#ifndef SULFUR_WINDOW_INTERNAL_H
#define SULFUR_WINDOW_INTERNAL_H

#include <sulfur/window.h>

#include <stddef.h>

struct sulfur_pane {
    sulfur_window *window;
    sulfur_window_rect bounds;
    int32_t stacking_order;
    bool visible;
};

struct sulfur_window {
    sulfur_window_context *context;
    sulfur_window_info requested;
    sulfur_window_info confirmed;
    sulfur_pane **panes;
    size_t pane_count;
    size_t pane_capacity;
    sulfur_pane *default_pane;
    void *native;
};

struct sulfur_window_context {
    sulfur_window **windows;
    size_t window_count;
    size_t window_capacity;
    void *native;
};

sulfur_status sulfur_window_wayland_context_init(sulfur_window_context *context);
void sulfur_window_wayland_context_destroy(sulfur_window_context *context);
sulfur_status sulfur_window_wayland_create(sulfur_window *window,
                                           const sulfur_window_config *config);
void sulfur_window_wayland_destroy(sulfur_window *window);
sulfur_status sulfur_window_wayland_poll(sulfur_window_context *context);
sulfur_status sulfur_window_wayland_wait(sulfur_window_context *context);
sulfur_status sulfur_window_wayland_present_solid(sulfur_window *window,
                                                   uint32_t red,
                                                   uint32_t green,
                                                   uint32_t blue);
sulfur_status sulfur_window_wayland_set_title(sulfur_window *window);
sulfur_status sulfur_window_wayland_set_resizable(sulfur_window *window);
sulfur_status sulfur_window_wayland_set_fullscreen(sulfur_window *window);
sulfur_status sulfur_window_wayland_set_maximized(sulfur_window *window);
sulfur_status sulfur_window_wayland_minimize(sulfur_window *window);
void sulfur_window_configure(sulfur_window *window, uint32_t width,
                             uint32_t height, bool fullscreen, bool maximized);
sulfur_status sulfur_window_config_resolve(const sulfur_window_config *config,
                                           sulfur_window_config *effective);

#endif
