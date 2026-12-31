#ifndef SULFUR_WINDOW_INTERNAL_H
#define SULFUR_WINDOW_INTERNAL_H

#include <sulfur/window.h>
#include <sulfur/input.h>

#include <stddef.h>
#include <stdatomic.h>

typedef struct sulfur_graphics_geometry sulfur_graphics_geometry;

typedef struct sulfur_pane_lifetime {
    struct sulfur_pane_lifetime *next;
    void (*destroyed)(void *user);
    void *user;
    /* Optional; see sulfur_pane_mark_changed. */
    void (*changed)(void *user, bool notify);
} sulfur_pane_lifetime;

typedef struct sulfur_pane_visual {
    double offset_x, offset_y, scale_x, scale_y, rotation, pivot_x, pivot_y, opacity;
    sulfur_graphics_color tint;
    sulfur_layout_insets clip;
    bool active;
} sulfur_pane_visual;

typedef struct sulfur_pane_layout_metrics {
    double width, height;
    double min_width, min_height, max_width, max_height;
    sulfur_layout_insets margin;
    bool visible, rtl;
} sulfur_pane_layout_metrics;

typedef struct sulfur_pane_control_ops {
    sulfur_status (*measure)(void *control, sulfur_pane_layout_metrics *metrics);
    sulfur_status (*height_for_width)(void *control, double width, double *height);
    void (*arrange)(void *control, sulfur_layout_rect bounds, sulfur_ui_control *previous_in_line);
    void (*attach)(void *control, sulfur_pane *parent);
    bool (*allows_parent)(const void *control, const sulfur_pane *parent);
    void (*location_changed)(void *control);
    void (*changed)(void *control, bool notify);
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
sulfur_status sulfur_pane_wrapped_height(sulfur_pane *pane, double width, double *height);
void sulfur_pane_layout_dirty(sulfur_pane *pane);
/* Pane geometry, visibility, scroll and appearance are drawn by the UI contexts whose controls,
   decorations or rendered panes share the pane's tree. Marking calls every changed callback in that
   tree with notify false, and returns false when they were all told since the last observation.
   Notifying calls them with notify true once the pane is consistent again. */
bool sulfur_pane_mark_changed(sulfur_pane *pane);
void sulfur_pane_notify_changed(sulfur_pane *pane);
void sulfur_pane_changes_observed(void);
/* Abandons the frame opened by sulfur_pane_frame_begin and drops the retained content. */
void sulfur_pane_frame_cancel(sulfur_pane *pane);
void sulfur_pane_layout_destroy(sulfur_pane *pane);
double sulfur_pane_scroll_by(sulfur_pane *pane, bool vertical, double delta);
bool sulfur_pane_layout_contains(const sulfur_pane *pane, double x, double y);
bool sulfur_pane_layout_visible(const sulfur_pane *pane);
sulfur_layout_rect sulfur_pane_layout_clip(const sulfur_pane *pane, bool include_self);
sulfur_status sulfur_pane_render_layout(sulfur_pane *pane, sulfur_graphics_target *target,
    bool local, bool apply_content_clip);

typedef struct sulfur_pane_axis_dimension {
    sulfur_layout_size size;
    double preferred, minimum, maximum;
} sulfur_pane_axis_dimension;

typedef sulfur_pane_axis_dimension (*sulfur_pane_axis_dimension_fn)(const void *items, size_t index);
double sulfur_pane_axis_extent(sulfur_pane_axis_dimension dimension, double available, bool definite);
double sulfur_pane_axis_fill_unit(size_t count, double budget, sulfur_pane_axis_dimension_fn get, const void *items);

typedef struct sulfur_pane_decoration_ops {
    sulfur_layout_insets (*insets)(void *decoration, sulfur_layout_rect inner, unsigned *state);
    sulfur_status (*arrange)(void *decoration, sulfur_layout_rect inner, unsigned state);
    void (*child_removed)(void *decoration, const sulfur_pane_child *child);
    void (*child_order_changed)(void *decoration);
    bool (*allows_parent)(void *decoration, const sulfur_pane *parent);
    void (*location_changed)(void *decoration);
    void (*changed)(void *decoration, bool notify);
    void (*destroy)(void *decoration);
    bool (*replaces_appearance)(void *decoration);
    sulfur_status (*render_background)(void *decoration, sulfur_graphics_target *target, sulfur_layout_rect bounds);
    sulfur_status (*render)(void *decoration, sulfur_graphics_target *target, double scale,
        double offset_x, double offset_y);
} sulfur_pane_decoration_ops;

typedef struct sulfur_pane_input_state {
    uint64_t focus, hover, capture, last_input_ns;
    sulfur_input_device_id capture_device, pointer_device;
    size_t capture_button;
    double x, y;
    bool pointer_known, routing;
} sulfur_pane_input_state;

void sulfur_pane_attach_decoration(sulfur_pane *pane, const sulfur_pane_decoration_ops *ops, void *decoration);
void sulfur_pane_set_tab_inactive(sulfur_pane *pane, bool inactive);
void sulfur_pane_set_reveal_extent(sulfur_pane *pane, bool horizontal, double extent);
sulfur_status sulfur_pane_arrange_decoration_child(sulfur_pane *pane, sulfur_layout_rect bounds);
sulfur_layout_rect sulfur_pane_decoration_clip(const sulfur_pane *pane);
bool sulfur_pane_decoration_recorded(const sulfur_pane *pane, const sulfur_graphics_target *target);
sulfur_status sulfur_pane_render_decoration(sulfur_pane *pane, sulfur_graphics_target *target, double scale);
sulfur_status sulfur_pane_resize_pair(sulfur_pane *parent, sulfur_pane *first, sulfur_pane *second,
    double first_size, double second_size, bool fixed);
uint64_t sulfur_pane_allocate_id(void);
void sulfur_window_pane_cursor(sulfur_pane *pane, bool horizontal, bool active);

struct sulfur_pane {
    sulfur_pane_lifetime *lifetime;
    sulfur_pane_input_function input;
    void *input_user;
    sulfur_pane_input_state input_state;
    bool appearance_shadow;
    sulfur_window *window;
    sulfur_pane *parent;
    uint64_t id;
    void *decoration;
    const sulfur_pane_decoration_ops *decoration_ops;
    bool decoration_child;
    bool decoration_clips_content;
    bool tab_inactive;
    bool reveal_limited, reveal_horizontal;
    double reveal_extent;
    double fill_unit;
    struct sulfur_ui_modal *layout_modal;
    sulfur_pane_layout_child *children;
    size_t child_count, child_capacity;
    sulfur_pane_layout layout;
    sulfur_pane_appearance appearance;
    sulfur_layout_rect layout_outer, layout_content;
    sulfur_pane_scroll scroll;
    double measured_width, measured_height;
    uint64_t layout_revision;
    bool resolved_rtl;
    bool has_layout, layout_dirty, measurement_dirty, has_appearance;
    bool measure_scroll_content;
    bool buttons_connected;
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
    uint64_t frame_serial;
    uint64_t change_epoch;
    uint64_t background_pass;
    struct sulfur_graphics_texture_watcher *watchers;
    struct sulfur_graphics_pane_cache *direct_cache;
    sulfur_layout_rect cached_layout_clip;
    sulfur_pane_visual visual;
};

struct sulfur_window {
    atomic_size_t references;
    sulfur_window_context *context;
    sulfur_window_information requested;
    sulfur_window_information confirmed;
    sulfur_pane **panes;
    size_t pane_count;
    size_t pane_capacity;
    sulfur_pane *default_pane;
    sulfur_graphics_target *(*pane_target)(sulfur_pane *pane);
    void (*pane_cursor)(sulfur_pane *pane, bool horizontal, bool active);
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

#ifdef _WIN32
sulfur_status sulfur_window_backend_context_init(sulfur_window_context *context);
sulfur_status sulfur_window_backend_context_destroy(sulfur_window_context *context);
sulfur_status sulfur_window_backend_create(sulfur_window *window,
                                           const sulfur_window_configuration *config);
sulfur_status sulfur_window_backend_destroy(sulfur_window *window);
void sulfur_window_backend_stop(sulfur_window *window);
sulfur_status sulfur_window_backend_poll(sulfur_window_context *context);
sulfur_status sulfur_window_backend_wait(sulfur_window_context *context);
sulfur_status sulfur_window_backend_attach_event_loop(sulfur_window_context *context,
                                                       sulfur_event_loop *loop,
                                                       sulfur_event_source *source);
sulfur_status sulfur_window_backend_detach_event_loop(sulfur_window_context *context);
sulfur_status sulfur_window_backend_attach_input(sulfur_window_context *context);
void sulfur_window_backend_detach_input(sulfur_window_context *context);
extern const sulfur_input_backend sulfur_window_input_backend;
sulfur_status sulfur_window_publish_event(sulfur_window *window, sulfur_window_event_kind kind);
sulfur_status sulfur_window_begin_content(sulfur_window *window, sulfur_graphics_target *target);
void sulfur_window_reap_panes(sulfur_window *window);
sulfur_status sulfur_window_backend_set_visible(sulfur_window *window, bool visible);
sulfur_status sulfur_window_backend_restore(sulfur_window *window);
sulfur_status sulfur_window_backend_set_title(sulfur_window *window);
sulfur_status sulfur_window_backend_set_resizable(sulfur_window *window);
sulfur_status sulfur_window_backend_set_fullscreen(sulfur_window *window);
sulfur_status sulfur_window_backend_set_maximized(sulfur_window *window);
sulfur_status sulfur_window_backend_minimize(sulfur_window *window);
#else
sulfur_status sulfur_window_wayland_context_init(sulfur_window_context *context);
sulfur_status sulfur_window_wayland_context_destroy(sulfur_window_context *context);
sulfur_status sulfur_window_wayland_create(sulfur_window *window,
                                           const sulfur_window_configuration *config);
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
#endif

void sulfur_window_configure(sulfur_window *window, uint32_t width,
                             uint32_t height, bool fullscreen, bool maximized);
/* Presentation rejects a frame that records nothing, but an empty pane, or a window whose panes are
   all hidden, is still a valid one: records a transparent clear when there is nothing else. */
sulfur_status sulfur_window_record_empty_frame(sulfur_graphics_target *target);
sulfur_status sulfur_window_config_resolve(const sulfur_window_configuration *config,
                                           sulfur_window_configuration *effective);
sulfur_status sulfur_window_pane_release_buffer(sulfur_pane *pane);
bool sulfur_window_pane_prefers_buffer(const sulfur_pane *pane, float preference,
                                       uint64_t estimated_bytes, uint64_t budget_bytes,
                                       uint64_t other_bytes);

#endif
