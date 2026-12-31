#ifndef SULFUR_WINDOW_H
#define SULFUR_WINDOW_H

#include <sulfur/device.h>
#include <sulfur/event.h>
#include <sulfur/graphics.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_window_context sulfur_window_context;
typedef struct sulfur_window sulfur_window;
typedef struct sulfur_pane sulfur_pane;
typedef struct sulfur_ui_control sulfur_ui_control;
typedef struct sulfur_input_event sulfur_input_event;
typedef struct sulfur_graphics_context sulfur_graphics_context;
typedef struct sulfur_graphics_target sulfur_graphics_target;
typedef struct sulfur_graphics_texture sulfur_graphics_texture;
typedef struct sulfur_input_context sulfur_input_context;
typedef struct sulfur_image sulfur_image;

typedef struct sulfur_window_rect {
    int32_t x;
    int32_t y;
    uint32_t width;
    uint32_t height;
} sulfur_window_rect;

typedef enum sulfur_window_decoration_mode {
    SULFUR_WINDOW_DECORATION_AUTO,
    SULFUR_WINDOW_DECORATION_LIBDECOR,
    SULFUR_WINDOW_DECORATION_SULFUR,
    SULFUR_WINDOW_DECORATION_NONE,
} sulfur_window_decoration_mode;

typedef enum sulfur_window_decoration_provider {
    SULFUR_WINDOW_DECORATION_PROVIDER_UNKNOWN,
    SULFUR_WINDOW_DECORATION_PROVIDER_NONE,
    SULFUR_WINDOW_DECORATION_PROVIDER_COMPOSITOR,
    SULFUR_WINDOW_DECORATION_PROVIDER_LIBDECOR,
    SULFUR_WINDOW_DECORATION_PROVIDER_SULFUR,
} sulfur_window_decoration_provider;

typedef enum sulfur_window_fullscreen_mode {
    SULFUR_WINDOW_FULLSCREEN_WINDOWED,
    SULFUR_WINDOW_FULLSCREEN_BORDERLESS,
    SULFUR_WINDOW_FULLSCREEN_EXCLUSIVE,
} sulfur_window_fullscreen_mode;

typedef struct sulfur_window_fullscreen_capabilities {
    bool borderless_supported;
    bool exclusive_supported;
} sulfur_window_fullscreen_capabilities;

typedef struct sulfur_window_configuration {
    const char *title;
    uint32_t width;
    uint32_t height;
    uint32_t min_width;
    uint32_t min_height;
    uint32_t max_width;
    uint32_t max_height;
    bool resizable;
    bool visible;
    bool fullscreen;
    bool maximized;
    bool decorated;
    sulfur_window_decoration_mode decoration_mode;
    const char *app_id;
    sulfur_window_fullscreen_mode fullscreen_mode;
} sulfur_window_configuration;

typedef struct sulfur_window_information {
    char title[128];
    uint32_t width;
    uint32_t height;
    uint32_t min_width;
    uint32_t min_height;
    uint32_t max_width;
    uint32_t max_height;
    bool resizable;
    bool visible;
    bool fullscreen;
    bool maximized;
    bool minimized;
    bool close_requested;
    bool decorated;
    uint32_t outer_width;
    uint32_t outer_height;
    uint32_t logical_width;
    uint32_t logical_height;
    uint32_t framebuffer_width;
    uint32_t framebuffer_height;
    double display_scale;
    uint64_t id;
    sulfur_window_decoration_mode decoration_mode;
    sulfur_window_decoration_provider decoration_provider;
    sulfur_window_fullscreen_mode fullscreen_mode;
    bool exclusive_fullscreen_supported;
    bool exclusive_fullscreen_fallback;
} sulfur_window_information;

typedef struct sulfur_window_display_information {
    uint64_t id;
    char name[128];
    char description[256];
    uint32_t mode_width;
    uint32_t mode_height;
    uint32_t refresh_millihz;
    uint32_t scale;
} sulfur_window_display_information;

typedef struct sulfur_layout_rect {
    double x, y, width, height;
} sulfur_layout_rect;

typedef struct sulfur_ui_insets {
    double left, top, right, bottom;
} sulfur_layout_insets;

typedef enum sulfur_pane_layout_mode {
    SULFUR_PANE_LAYOUT_ABSOLUTE, SULFUR_PANE_LAYOUT_ROW, SULFUR_PANE_LAYOUT_COLUMN,
} sulfur_pane_layout_mode;

typedef enum sulfur_layout_size_mode {
    SULFUR_LAYOUT_SIZE_CONTENT, SULFUR_LAYOUT_SIZE_FIXED,
    SULFUR_LAYOUT_SIZE_PERCENT, SULFUR_LAYOUT_SIZE_FILL,
} sulfur_layout_size_mode;

typedef struct sulfur_layout_size {
    sulfur_layout_size_mode mode;
    double value;
} sulfur_layout_size;

typedef enum sulfur_layout_horizontal {
    SULFUR_LAYOUT_LEFT, SULFUR_LAYOUT_CENTER, SULFUR_LAYOUT_RIGHT, SULFUR_LAYOUT_STRETCH_X,
} sulfur_layout_horizontal;

typedef enum sulfur_layout_vertical {
    SULFUR_LAYOUT_TOP, SULFUR_LAYOUT_MIDDLE, SULFUR_LAYOUT_BOTTOM, SULFUR_LAYOUT_STRETCH_Y,
} sulfur_layout_vertical;

typedef enum sulfur_layout_overflow {
    SULFUR_LAYOUT_CLIP, SULFUR_LAYOUT_SCROLL, SULFUR_LAYOUT_VISIBLE,
} sulfur_layout_overflow;

typedef struct sulfur_layout_item {
    sulfur_layout_size width, height;
    double shrink;
    bool absolute;
    bool reserve_hidden;
    bool align_horizontal, align_vertical;
    sulfur_layout_horizontal horizontal;
    sulfur_layout_vertical vertical;
    double x, y;
} sulfur_layout_item;

typedef struct sulfur_pane_layout {
    sulfur_pane_layout_mode mode;
    sulfur_layout_horizontal horizontal;
    sulfur_layout_vertical vertical;
    sulfur_layout_overflow overflow;
    bool wrap;
    double gap, line_gap;
    sulfur_layout_insets padding, border, margin;
    double min_width, min_height, max_width, max_height;
    double preferred_width, preferred_height;
    bool rtl;
} sulfur_pane_layout;

typedef struct sulfur_pane_scroll {
    double x, y, max_x, max_y;
    double content_width, content_height;
} sulfur_pane_scroll;

typedef struct sulfur_pane_appearance {
    sulfur_graphics_color background, border;
    float radius;
    float opacity;
} sulfur_pane_appearance;

typedef struct sulfur_pane_child {
    sulfur_pane *pane;
    sulfur_ui_control *control;
    sulfur_layout_item item;
} sulfur_pane_child;

typedef struct sulfur_pane_input_result {
    bool consumed;
    bool capture;
} sulfur_pane_input_result;

typedef sulfur_status (*sulfur_pane_input_function)(sulfur_pane *pane, const sulfur_input_event *event,
    sulfur_layout_rect viewport, sulfur_pane_input_result *result, void *user);

sulfur_status sulfur_pane_set_input_handler(sulfur_pane *pane, sulfur_pane_input_function handler, void *user);
sulfur_status sulfur_pane_focus_input(sulfur_pane *root, sulfur_pane *pane);
sulfur_status sulfur_pane_route_input(sulfur_pane *root, const sulfur_input_event *event, bool *consumed);

sulfur_layout_insets sulfur_layout_insets_uniform(double size);
sulfur_layout_insets sulfur_layout_insets_axes(double horizontal, double vertical);
sulfur_status sulfur_pane_create_detached(sulfur_pane **pane);
sulfur_status sulfur_pane_set_layout(sulfur_pane *pane, const sulfur_pane_layout *layout);
sulfur_status sulfur_pane_set_appearance(sulfur_pane *pane, const sulfur_pane_appearance *appearance);
sulfur_status sulfur_pane_insert_pane(sulfur_pane *parent, sulfur_pane *child, size_t position,
    const sulfur_layout_item *item);
sulfur_status sulfur_pane_remove_child(sulfur_pane *parent, size_t position);
size_t sulfur_pane_child_count(const sulfur_pane *pane);
sulfur_status sulfur_pane_get_child(const sulfur_pane *pane, size_t position, sulfur_pane_child *child);
sulfur_pane *sulfur_pane_get_parent(const sulfur_pane *pane);
sulfur_status sulfur_pane_measure(sulfur_pane *pane, double *width, double *height);
sulfur_status sulfur_pane_resolve_layout(sulfur_pane *pane);
sulfur_status sulfur_pane_arrange(sulfur_pane *pane, sulfur_layout_rect bounds);
sulfur_status sulfur_pane_get_layout_bounds(sulfur_pane *pane, sulfur_layout_rect *outer,
    sulfur_layout_rect *content);
sulfur_status sulfur_pane_set_scroll(sulfur_pane *pane, double x, double y);
sulfur_status sulfur_pane_get_scroll(sulfur_pane *pane, sulfur_pane_scroll *scroll);
sulfur_status sulfur_pane_scroll_at(sulfur_pane *pane, double x, double y,
    double dx, double dy, bool *handled);
sulfur_status sulfur_pane_draw_background(sulfur_pane *pane, sulfur_graphics_target *target);

typedef struct sulfur_pane_configuration {
    sulfur_window_rect bounds;
    int32_t stacking_order;
    bool visible;
    bool buffered;
} sulfur_pane_configuration;

typedef struct sulfur_pane_information {
    sulfur_window_rect bounds;
    int32_t stacking_order;
    bool visible;
    bool buffered;
} sulfur_pane_information;

typedef struct sulfur_pane_render_stats {
    uint64_t render_count;
    uint64_t reuse_count;
} sulfur_pane_render_stats;

typedef struct sulfur_window_render_stats {
    uint32_t direct_panes;
    uint32_t buffered_panes;
    uint64_t cache_hits;
    uint64_t pane_redraws;
    uint64_t retained_gpu_bytes;
} sulfur_window_render_stats;

typedef enum sulfur_window_event_kind {
    SULFUR_WINDOW_CONFIGURED,
    SULFUR_WINDOW_CLOSE_REQUESTED,
} sulfur_window_event_kind;

typedef struct sulfur_window_event {
    sulfur_window_event_kind kind;
    sulfur_window *window;
    sulfur_window_information info;
} sulfur_window_event;

extern const sulfur_event_type sulfur_window_event_type;

void sulfur_window_configuration_default(sulfur_window_configuration *config);
sulfur_status sulfur_window_context_create(sulfur_window_context **context);
void sulfur_window_context_destroy(sulfur_window_context *context);
sulfur_status sulfur_window_context_destroy_checked(sulfur_window_context *context);
sulfur_status sulfur_window_context_get_graphics(sulfur_window_context *context,
                                                  sulfur_graphics_context **graphics);
size_t sulfur_window_display_count(const sulfur_window_context *context);
sulfur_status sulfur_window_get_display(const sulfur_window_context *context,
    size_t index, sulfur_window_display_information *info);
sulfur_status sulfur_window_poll_events(sulfur_window_context *context);
sulfur_status sulfur_window_wait_events(sulfur_window_context *context);
sulfur_status sulfur_window_attach_event_loop(sulfur_window_context *context,
                                               sulfur_event_loop *loop);
sulfur_status sulfur_window_detach_event_loop(sulfur_window_context *context);
sulfur_status sulfur_window_attach_input(sulfur_window_context *context,
                                         sulfur_input_context *input);
sulfur_status sulfur_window_detach_input(sulfur_window_context *context);
sulfur_status sulfur_window_create(sulfur_window_context *context,
                                   const sulfur_window_configuration *config,
                                   sulfur_window **window);
void sulfur_window_destroy(sulfur_window *window);
sulfur_status sulfur_window_destroy_checked(sulfur_window *window);
sulfur_status sulfur_window_get_information(const sulfur_window *window,
                                     sulfur_window_information *info);
sulfur_status sulfur_window_get_requested_information(const sulfur_window *window,
                                               sulfur_window_information *info);
sulfur_status sulfur_window_set_title(sulfur_window *window, const char *title);
sulfur_status sulfur_window_set_title_icon(sulfur_window *window, const sulfur_image *image);
sulfur_status sulfur_window_set_application_icon(sulfur_window *window, const sulfur_image *image);
sulfur_status sulfur_window_set_resizable(sulfur_window *window, bool resizable);
sulfur_status sulfur_window_request_size(sulfur_window *window, uint32_t width, uint32_t height);
sulfur_status sulfur_window_set_size_limits(sulfur_window *window,
                                             uint32_t min_width, uint32_t min_height,
                                             uint32_t max_width, uint32_t max_height);
sulfur_status sulfur_window_set_visible(sulfur_window *window, bool visible);
sulfur_status sulfur_window_get_fullscreen_capabilities(
    const sulfur_window_context *context,
    sulfur_window_fullscreen_capabilities *capabilities);
sulfur_status sulfur_window_set_fullscreen(sulfur_window *window, bool fullscreen);
sulfur_status sulfur_window_set_fullscreen_mode(sulfur_window *window,
                                                sulfur_window_fullscreen_mode mode);
sulfur_status sulfur_window_set_fullscreen_display(sulfur_window *window, uint64_t display_id);
sulfur_status sulfur_window_set_presentation_preference(sulfur_window *window,
    sulfur_graphics_presentation_preference preference);
sulfur_status sulfur_window_get_presentation_information(const sulfur_window *window,
    sulfur_graphics_presentation_information *info);
sulfur_status sulfur_window_set_maximized(sulfur_window *window, bool maximized);
sulfur_status sulfur_window_request_minimize(sulfur_window *window);
sulfur_status sulfur_window_request_restore(sulfur_window *window);
sulfur_status sulfur_window_request_close(sulfur_window *window);
bool sulfur_window_should_close(const sulfur_window *window);
sulfur_status sulfur_window_frame_begin(sulfur_window *window,
                                         sulfur_graphics_target **target);
sulfur_status sulfur_window_frame_end(sulfur_window *window);
sulfur_status sulfur_window_frame_present(sulfur_window *window, bool *presented);
sulfur_status sulfur_window_get_render_stats(const sulfur_window *window,
                                              sulfur_window_render_stats *stats);
sulfur_status sulfur_pane_frame_begin(sulfur_pane *pane,
                                       sulfur_graphics_target **target);
sulfur_status sulfur_pane_frame_end(sulfur_pane *pane);
sulfur_status sulfur_pane_frame_reuse(sulfur_pane *pane);
sulfur_status sulfur_pane_invalidate(sulfur_pane *pane);
sulfur_status sulfur_pane_get_render_stats(const sulfur_pane *pane,
                                           sulfur_pane_render_stats *stats);
sulfur_status sulfur_pane_set_retention_override(sulfur_pane *pane,
                                                 float preference);
sulfur_status sulfur_pane_clear_retention_override(sulfur_pane *pane);

sulfur_status sulfur_window_get_default_pane(sulfur_window *window,
                                             sulfur_pane **pane);
sulfur_status sulfur_pane_create(sulfur_window *window,
                                  const sulfur_pane_configuration *config,
                                  sulfur_pane **pane);
sulfur_status sulfur_pane_create_virtual(sulfur_graphics_context *graphics,
                                         uint32_t width, uint32_t height,
                                         sulfur_pane **pane);
void sulfur_pane_destroy(sulfur_pane *pane);
uint64_t sulfur_pane_id(const sulfur_pane *pane);
sulfur_window *sulfur_pane_get_window(const sulfur_pane *pane);
sulfur_status sulfur_pane_get_texture(sulfur_pane *pane,
                                      sulfur_graphics_texture **borrowed_texture);
sulfur_status sulfur_pane_get_information(const sulfur_pane *pane,
                                    sulfur_pane_information *info);
sulfur_status sulfur_pane_set_size(sulfur_pane *pane,
                                   uint32_t width, uint32_t height);
sulfur_status sulfur_pane_set_bounds(sulfur_pane *pane,
                                      const sulfur_window_rect *bounds);
sulfur_status sulfur_pane_set_stacking_order(sulfur_pane *pane,
                                              int32_t stacking_order);
sulfur_status sulfur_pane_set_visible(sulfur_pane *pane, bool visible);

#ifdef __cplusplus
}
#endif

#endif
