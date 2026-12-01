#ifndef SULFUR_WINDOW_INTERNAL_H
#define SULFUR_WINDOW_INTERNAL_H

#include <sulfur/window.h>

#include <stddef.h>
#include <stdatomic.h>

typedef struct sulfur_graphics_geometry sulfur_graphics_geometry;

typedef struct sulfur_pane_layout_metrics {
    double width, height;
    double min_width, min_height, max_width, max_height;
    sulfur_layout_insets margin;
    bool visible;
} sulfur_pane_layout_metrics;

typedef struct sulfur_pane_control_ops {
    sulfur_status (*measure)(void *control, sulfur_pane_layout_metrics *metrics);
    void (*arrange)(void *control, sulfur_layout_rect bounds);
    void (*attach)(void *control, sulfur_pane *parent);
} sulfur_pane_control_ops;

typedef struct sulfur_pane_layout_child {
    sulfur_pane_child child;
    const sulfur_pane_control_ops *ops;
    sulfur_pane_layout_metrics metrics;
    double main, cross;
    bool participating;
} sulfur_pane_layout_child;

sulfur_status sulfur_pane_insert_control_internal(sulfur_pane *parent, sulfur_pane *previous,
    sulfur_ui_control *control, const sulfur_pane_control_ops *ops, size_t position,
    const sulfur_layout_item *item);
void sulfur_pane_detach_control(sulfur_pane *parent, sulfur_ui_control *control);
void sulfur_pane_layout_dirty(sulfur_pane *pane);
void sulfur_pane_layout_destroy(sulfur_pane *pane);
double sulfur_pane_scroll_by(sulfur_pane *pane, bool vertical, double delta);
bool sulfur_pane_layout_contains(const sulfur_pane *pane, double x, double y);
bool sulfur_pane_layout_visible(const sulfur_pane *pane);
sulfur_layout_rect sulfur_pane_layout_clip(const sulfur_pane *pane, bool include_self);
sulfur_status sulfur_pane_render_layout(sulfur_pane *pane, sulfur_graphics_target *target,
    bool local, bool apply_content_clip);

struct sulfur_pane {
    sulfur_window *window;
    sulfur_pane *parent;
    sulfur_pane_layout_child *children;
    size_t child_count, child_capacity;
    sulfur_pane_layout layout;
    sulfur_pane_appearance appearance;
    sulfur_layout_rect layout_outer, layout_content;
    sulfur_pane_scroll scroll;
    double measured_width, measured_height;
    bool has_layout, layout_dirty, measurement_dirty, has_appearance;
    sulfur_graphics_target *virtual_target;
    sulfur_graphics_target *buffer_target;
    sulfur_graphics_geometry *buffer_quad;
    sulfur_window_rect bounds;
    int32_t stacking_order;
    bool visible;
    bool buffered;
    bool policy_buffered;
    bool retention_override_set;
    bool mode_pending_redraw;
    float retention_override;
    float reuse_tendency;
    uint32_t last_content_cost;
    uint64_t retained_bytes;
    bool cache_valid;
    bool destroy_pending;
    uint32_t cache_scale;
    uint32_t cache_width;
    uint32_t cache_height;
    uint64_t render_count;
    uint64_t reuse_count;
    struct sulfur_graphics_texture_watcher *watchers;
    struct sulfur_graphics_pane_cache *direct_cache;
    sulfur_layout_rect cached_layout_clip;
};

struct sulfur_window {
    atomic_size_t references;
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
    sulfur_event_context *events;
    sulfur_event_loop *event_loop;
    sulfur_event_source event_source;
    sulfur_status event_status;
    sulfur_input_context *input;
    uint64_t next_window_id;
};

sulfur_status sulfur_window_wayland_context_init(sulfur_window_context *context);
sulfur_status sulfur_window_wayland_context_destroy(sulfur_window_context *context);
sulfur_status sulfur_window_wayland_create(sulfur_window *window,
                                           const sulfur_window_config *config);
sulfur_status sulfur_window_wayland_destroy(sulfur_window *window);
void sulfur_window_wayland_stop(sulfur_window *window);
sulfur_status sulfur_window_wayland_close_event(sulfur_window *window);
sulfur_status sulfur_window_wayland_poll(sulfur_window_context *context);
sulfur_status sulfur_window_wayland_wait(sulfur_window_context *context);
sulfur_status sulfur_window_wayland_attach_event_loop(sulfur_window_context *context,
                                                       sulfur_event_loop *loop,
                                                       sulfur_event_source *source);
sulfur_status sulfur_window_wayland_detach_event_loop(sulfur_window_context *context);
sulfur_status sulfur_window_wayland_attach_input(sulfur_window_context *context);
void sulfur_window_wayland_detach_input(sulfur_window_context *context);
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
sulfur_status sulfur_window_pane_release_buffer(sulfur_pane *pane);
bool sulfur_window_pane_prefers_buffer(const sulfur_pane *pane, float preference,
                                       uint64_t estimated_bytes, uint64_t budget_bytes,
                                       uint64_t other_bytes);

#endif
