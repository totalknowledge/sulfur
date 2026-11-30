#ifndef SULFUR_WINDOW_H
#define SULFUR_WINDOW_H

#include <sulfur/device.h>
#include <sulfur/event.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_window_context sulfur_window_context;
typedef struct sulfur_window sulfur_window;
typedef struct sulfur_pane sulfur_pane;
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

typedef struct sulfur_window_config {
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
} sulfur_window_config;

typedef struct sulfur_window_info {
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
} sulfur_window_info;

typedef struct sulfur_pane_config {
    sulfur_window_rect bounds;
    int32_t stacking_order;
    bool visible;
    bool buffered;
} sulfur_pane_config;

typedef struct sulfur_pane_info {
    sulfur_window_rect bounds;
    int32_t stacking_order;
    bool visible;
    bool buffered;
} sulfur_pane_info;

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
    /* Borrowed for the callback. Native resources may already be closed. */
    sulfur_window *window;
    sulfur_window_info info;
} sulfur_window_event;

extern const sulfur_event_type sulfur_window_event_type;

void sulfur_window_config_default(sulfur_window_config *config);
sulfur_status sulfur_window_context_create(sulfur_window_context **context);
void sulfur_window_context_destroy(sulfur_window_context *context);
/* RESOURCE_BUSY preserves ownership for a later cleanup attempt. */
sulfur_status sulfur_window_context_destroy_checked(sulfur_window_context *context);
sulfur_status sulfur_window_context_get_graphics(sulfur_window_context *context,
                                                  sulfur_graphics_context **graphics);
sulfur_status sulfur_window_poll_events(sulfur_window_context *context);
sulfur_status sulfur_window_wait_events(sulfur_window_context *context);
sulfur_status sulfur_window_attach_event_loop(sulfur_window_context *context,
                                               sulfur_event_loop *loop);
sulfur_status sulfur_window_detach_event_loop(sulfur_window_context *context);
/* Attach borrowed Input to the Window context's existing Event Loop. */
sulfur_status sulfur_window_attach_input(sulfur_window_context *context,
                                         sulfur_input_context *input);
sulfur_status sulfur_window_detach_input(sulfur_window_context *context);
sulfur_status sulfur_window_create(sulfur_window_context *context,
                                   const sulfur_window_config *config,
                                   sulfur_window **window);
void sulfur_window_destroy(sulfur_window *window);
/* RESOURCE_BUSY preserves ownership for a later cleanup attempt. */
sulfur_status sulfur_window_destroy_checked(sulfur_window *window);
sulfur_status sulfur_window_get_info(const sulfur_window *window,
                                     sulfur_window_info *info);
sulfur_status sulfur_window_get_requested_info(const sulfur_window *window,
                                               sulfur_window_info *info);
sulfur_status sulfur_window_set_title(sulfur_window *window, const char *title);
sulfur_status sulfur_window_set_title_icon(sulfur_window *window, const sulfur_image *image);
sulfur_status sulfur_window_set_resizable(sulfur_window *window, bool resizable);
sulfur_status sulfur_window_set_size_limits(sulfur_window *window,
                                             uint32_t min_width, uint32_t min_height,
                                             uint32_t max_width, uint32_t max_height);
sulfur_status sulfur_window_set_visible(sulfur_window *window, bool visible);
sulfur_status sulfur_window_set_fullscreen(sulfur_window *window, bool fullscreen);
sulfur_status sulfur_window_set_maximized(sulfur_window *window, bool maximized);
sulfur_status sulfur_window_request_minimize(sulfur_window *window);
sulfur_status sulfur_window_request_restore(sulfur_window *window);
sulfur_status sulfur_window_request_close(sulfur_window *window);
bool sulfur_window_should_close(const sulfur_window *window);
sulfur_status sulfur_window_frame_begin(sulfur_window *window,
                                         sulfur_graphics_target **target);
sulfur_status sulfur_window_frame_end(sulfur_window *window);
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
                                  const sulfur_pane_config *config,
                                  sulfur_pane **pane);
sulfur_status sulfur_pane_create_virtual(sulfur_graphics_context *graphics,
                                         uint32_t width, uint32_t height,
                                         sulfur_pane **pane);
void sulfur_pane_destroy(sulfur_pane *pane);
sulfur_window *sulfur_pane_get_window(const sulfur_pane *pane);
sulfur_status sulfur_pane_get_texture(sulfur_pane *pane,
                                      sulfur_graphics_texture **borrowed_texture);
sulfur_status sulfur_pane_get_info(const sulfur_pane *pane,
                                    sulfur_pane_info *info);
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
