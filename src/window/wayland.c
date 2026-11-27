#define _POSIX_C_SOURCE 200809L

#include "window/window_internal.h"
#include "window/cursor-shape-client-protocol.h"
#include "window/xdg-decoration-client-protocol.h"
#include "window/xdg-shell-client-protocol.h"

#include <wayland-client.h>

#include <errno.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

enum {
    DECORATION_BORDER = 5,
    DECORATION_TITLE = 40,
    DECORATION_BUTTON = 36,
};

enum decoration_target {
    DECORATION_TARGET_NONE,
    DECORATION_TARGET_TITLE,
    DECORATION_TARGET_MINIMIZE,
    DECORATION_TARGET_MAXIMIZE,
    DECORATION_TARGET_CLOSE,
};

static const struct wl_pointer_listener pointer_listener;
static const struct wl_keyboard_listener keyboard_listener;
static const struct wl_seat_listener seat_listener;
static sulfur_status redraw_decoration(sulfur_window *window);

struct title_font {
    unsigned char *data;
    size_t size;
    uint32_t cmap;
    uint32_t glyf;
    uint32_t loca;
    uint32_t hmtx;
    uint32_t glyf_length;
    uint32_t loca_length;
    uint16_t units_per_em;
    uint16_t glyph_count;
    uint16_t metric_count;
    int16_t ascent;
    int16_t descent;
    bool short_loca;
};

struct sulfur_wayland_context {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct xdg_wm_base *wm_base;
    struct wl_shm *shm;
    struct wl_subcompositor *subcompositor;
    struct wl_seat *seat;
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    struct wp_cursor_shape_manager_v1 *cursor_manager;
    struct wp_cursor_shape_device_v1 *cursor_device;
    sulfur_window_context *owner;
    sulfur_window *pointer_window;
    uint32_t pointer_serial;
    int32_t pointer_x;
    int32_t pointer_y;
    struct title_font font;
    struct zxdg_decoration_manager_v1 *decoration_manager;
};

struct sulfur_wayland_window {
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    struct wl_surface *content_surface;
    struct wl_subsurface *content_subsurface;
    struct zxdg_toplevel_decoration_v1 *decoration;
    struct wl_buffer *buffer;
    struct wl_buffer *decoration_buffer;
    bool configured;
    bool decoration_configured;
    bool pending_server_decoration;
    bool client_decoration;
    bool focused;
    bool can_minimize;
    bool can_maximize;
    bool pressed;
    enum decoration_target hovered_target;
    enum decoration_target pressed_target;
    uint32_t outer_width;
    uint32_t outer_height;
    uint32_t last_title_click_time;
    int32_t last_title_click_x;
    int32_t last_title_click_y;
    uint8_t *title_mask;
    uint32_t title_mask_width;
    uint32_t title_mask_height;
    char title_mask_text[128];
    uint32_t pending_width;
    uint32_t pending_height;
    bool pending_fullscreen;
    bool pending_maximized;
    uint32_t red;
    uint32_t green;
    uint32_t blue;
    sulfur_status presentation_status;
};

static void registry_global(void *data, struct wl_registry *registry,
                            uint32_t name, const char *interface, uint32_t version)
{
    struct sulfur_wayland_context *native = data;
    if (strcmp(interface, wl_compositor_interface.name) == 0 && native->compositor == NULL) {
        native->compositor = wl_registry_bind(registry, name, &wl_compositor_interface,
                                              version < 6U ? version : 6U);
    } else if (strcmp(interface, xdg_wm_base_interface.name) == 0 && native->wm_base == NULL) {
        native->wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface,
                                           version < 6U ? version : 6U);
    } else if (strcmp(interface, wl_shm_interface.name) == 0 && native->shm == NULL) {
        native->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1U);
    } else if (strcmp(interface, zxdg_decoration_manager_v1_interface.name) == 0 &&
               native->decoration_manager == NULL) {
        native->decoration_manager = wl_registry_bind(
            registry, name, &zxdg_decoration_manager_v1_interface, 1U);
    } else if (strcmp(interface, wl_subcompositor_interface.name) == 0 &&
               native->subcompositor == NULL) {
        native->subcompositor = wl_registry_bind(registry, name,
                                                 &wl_subcompositor_interface, 1U);
    } else if (strcmp(interface, wl_seat_interface.name) == 0 && native->seat == NULL) {
        native->seat = wl_registry_bind(registry, name, &wl_seat_interface,
                                        version < 5U ? version : 5U);
    } else if (strcmp(interface, wp_cursor_shape_manager_v1_interface.name) == 0 &&
               native->cursor_manager == NULL) {
        native->cursor_manager = wl_registry_bind(
            registry, name, &wp_cursor_shape_manager_v1_interface, 1U);
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)data;
    (void)registry;
    (void)name;
}

static const struct wl_registry_listener registry_listener = {
    .global = registry_global,
    .global_remove = registry_global_remove,
};

static void wm_base_ping(void *data, struct xdg_wm_base *wm_base, uint32_t serial)
{
    (void)data;
    xdg_wm_base_pong(wm_base, serial);
}

static const struct xdg_wm_base_listener wm_base_listener = {
    .ping = wm_base_ping,
};

static void seat_capabilities(void *data, struct wl_seat *seat, uint32_t capabilities)
{
    struct sulfur_wayland_context *native = data;
    if ((capabilities & WL_SEAT_CAPABILITY_POINTER) != 0U && native->pointer == NULL) {
        native->pointer = wl_seat_get_pointer(seat);
        if (native->pointer != NULL) {
            if (wl_pointer_add_listener(native->pointer, &pointer_listener, native) < 0) {
                if (wl_pointer_get_version(native->pointer) >= 3U) {
                    wl_pointer_release(native->pointer);
                } else {
                    wl_pointer_destroy(native->pointer);
                }
                native->pointer = NULL;
            } else if (native->cursor_manager != NULL) {
                native->cursor_device = wp_cursor_shape_manager_v1_get_pointer(
                    native->cursor_manager, native->pointer);
            }
        }
    } else if ((capabilities & WL_SEAT_CAPABILITY_POINTER) == 0U && native->pointer != NULL) {
        native->pointer_window = NULL;
        if (native->cursor_device != NULL) {
            wp_cursor_shape_device_v1_destroy(native->cursor_device);
            native->cursor_device = NULL;
        }
        if (wl_pointer_get_version(native->pointer) >= 3U) {
            wl_pointer_release(native->pointer);
        } else {
            wl_pointer_destroy(native->pointer);
        }
        native->pointer = NULL;
    }
    if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) != 0U && native->keyboard == NULL) {
        native->keyboard = wl_seat_get_keyboard(seat);
        if (native->keyboard != NULL &&
            wl_keyboard_add_listener(native->keyboard, &keyboard_listener, native) < 0) {
            if (wl_keyboard_get_version(native->keyboard) >= 3U) {
                wl_keyboard_release(native->keyboard);
            } else {
                wl_keyboard_destroy(native->keyboard);
            }
            native->keyboard = NULL;
        }
    } else if ((capabilities & WL_SEAT_CAPABILITY_KEYBOARD) == 0U && native->keyboard != NULL) {
        if (wl_keyboard_get_version(native->keyboard) >= 3U) {
            wl_keyboard_release(native->keyboard);
        } else {
            wl_keyboard_destroy(native->keyboard);
        }
        native->keyboard = NULL;
    }
}

static void seat_name(void *data, struct wl_seat *seat, const char *name)
{
    (void)data;
    (void)seat;
    (void)name;
}

static const struct wl_seat_listener seat_listener = {
    .capabilities = seat_capabilities,
    .name = seat_name,
};

sulfur_status sulfur_window_wayland_context_init(sulfur_window_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct sulfur_wayland_context *native = calloc(1U, sizeof(*native));
    if (native == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    context->native = native;
    native->owner = context;
    native->display = wl_display_connect(NULL);
    if (native->display == NULL) {
        sulfur_window_wayland_context_destroy(context);
        return SULFUR_STATUS_UNSUPPORTED;
    }
    native->registry = wl_display_get_registry(native->display);
    if (native->registry == NULL ||
        wl_registry_add_listener(native->registry, &registry_listener, native) < 0 ||
        wl_display_roundtrip(native->display) < 0 ||
        native->compositor == NULL || native->wm_base == NULL ||
        xdg_wm_base_add_listener(native->wm_base, &wm_base_listener, native) < 0) {
        sulfur_window_wayland_context_destroy(context);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (native->seat != NULL &&
        wl_seat_add_listener(native->seat, &seat_listener, native) < 0) {
        sulfur_window_wayland_context_destroy(context);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_window_wayland_context_destroy(sulfur_window_context *context)
{
    if (context == NULL || context->native == NULL) {
        return;
    }
    struct sulfur_wayland_context *native = context->native;
    if (native->cursor_device != NULL) {
        wp_cursor_shape_device_v1_destroy(native->cursor_device);
    }
    if (native->cursor_manager != NULL) {
        wp_cursor_shape_manager_v1_destroy(native->cursor_manager);
    }
    if (native->pointer != NULL) {
        if (wl_pointer_get_version(native->pointer) >= 3U) {
            wl_pointer_release(native->pointer);
        } else {
            wl_pointer_destroy(native->pointer);
        }
    }
    if (native->keyboard != NULL) {
        if (wl_keyboard_get_version(native->keyboard) >= 3U) {
            wl_keyboard_release(native->keyboard);
        } else {
            wl_keyboard_destroy(native->keyboard);
        }
    }
    if (native->seat != NULL) {
        if (wl_seat_get_version(native->seat) >= 5U) {
            wl_seat_release(native->seat);
        } else {
            wl_seat_destroy(native->seat);
        }
    }
    if (native->subcompositor != NULL) {
        wl_subcompositor_destroy(native->subcompositor);
    }
    if (native->decoration_manager != NULL) {
        zxdg_decoration_manager_v1_destroy(native->decoration_manager);
    }
    if (native->shm != NULL) {
        wl_shm_destroy(native->shm);
    }
    if (native->wm_base != NULL) {
        xdg_wm_base_destroy(native->wm_base);
    }
    if (native->compositor != NULL) {
        wl_compositor_destroy(native->compositor);
    }
    if (native->registry != NULL) {
        wl_registry_destroy(native->registry);
    }
    if (native->display != NULL) {
        wl_display_disconnect(native->display);
    }
    free(native->font.data);
    free(native);
    context->native = NULL;
}

static void surface_enter(void *data, struct wl_surface *surface, struct wl_output *output)
{
    (void)data;
    (void)surface;
    (void)output;
}

static void surface_leave(void *data, struct wl_surface *surface, struct wl_output *output)
{
    (void)data;
    (void)surface;
    (void)output;
}

static void surface_preferred_scale(void *data, struct wl_surface *surface, int32_t factor)
{
    sulfur_window *window = data;
    if (factor > 0) {
        double previous_scale = window->confirmed.display_scale;
        window->confirmed.display_scale = factor;
        uint64_t width = (uint64_t)window->confirmed.logical_width * (uint32_t)factor;
        uint64_t height = (uint64_t)window->confirmed.logical_height * (uint32_t)factor;
        window->confirmed.framebuffer_width = width > UINT32_MAX ? UINT32_MAX : (uint32_t)width;
        window->confirmed.framebuffer_height = height > UINT32_MAX ? UINT32_MAX : (uint32_t)height;
        wl_surface_set_buffer_scale(surface, factor);
        struct sulfur_wayland_window *native = window->native;
        if (native->buffer != NULL && previous_scale != factor) {
            if (native->client_decoration) {
                native->presentation_status = redraw_decoration(window);
                if (native->presentation_status != SULFUR_STATUS_SUCCESS) {
                    return;
                }
            }
            native->presentation_status = sulfur_window_wayland_present_solid(
                window, native->red, native->green, native->blue);
        }
    }
}

static void surface_preferred_transform(void *data, struct wl_surface *surface, uint32_t transform)
{
    (void)data;
    (void)surface;
    (void)transform;
}

static const struct wl_surface_listener surface_listener = {
    .enter = surface_enter,
    .leave = surface_leave,
    .preferred_buffer_scale = surface_preferred_scale,
    .preferred_buffer_transform = surface_preferred_transform,
};

static void decoration_configure(void *data,
                                 struct zxdg_toplevel_decoration_v1 *decoration,
                                 uint32_t mode)
{
    (void)decoration;
    sulfur_window *window = data;
    struct sulfur_wayland_window *native = window->native;
    native->decoration_configured = true;
    native->pending_server_decoration =
        mode == ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
}

static const struct zxdg_toplevel_decoration_v1_listener decoration_listener = {
    .configure = decoration_configure,
};

static uint32_t decoration_border(const sulfur_window *window, bool maximized)
{
    const struct sulfur_wayland_window *native = window->native;
    return native->client_decoration && !maximized ? DECORATION_BORDER : 0U;
}

static int32_t geometry_limit(uint32_t content, uint32_t extra)
{
    return content == 0U ? 0 : (int32_t)(content > INT32_MAX - extra
        ? INT32_MAX : content + extra);
}

static void set_size_limits(sulfur_window *window)
{
    struct sulfur_wayland_window *native = window->native;
    const sulfur_window_info *requested = &window->requested;
    uint32_t border = decoration_border(window, window->confirmed.maximized);
    uint32_t extra_width = 2U * border;
    uint32_t extra_height = native->client_decoration ? DECORATION_TITLE + border : 0U;
    uint32_t min_width = requested->resizable ? requested->min_width
        : window->confirmed.logical_width;
    uint32_t min_height = requested->resizable ? requested->min_height
        : window->confirmed.logical_height;
    uint32_t max_width = requested->resizable ? requested->max_width
        : window->confirmed.logical_width;
    uint32_t max_height = requested->resizable ? requested->max_height
        : window->confirmed.logical_height;
    xdg_toplevel_set_min_size(native->toplevel, geometry_limit(min_width, extra_width),
                              geometry_limit(min_height, extra_height));
    xdg_toplevel_set_max_size(native->toplevel, geometry_limit(max_width, extra_width),
                              geometry_limit(max_height, extra_height));
}

static void xdg_surface_configure_event(void *data, struct xdg_surface *xdg_surface,
                                        uint32_t serial)
{
    sulfur_window *window = data;
    struct sulfur_wayland_window *native = window->native;
    xdg_surface_ack_configure(xdg_surface, serial);
    uint32_t previous_width = window->confirmed.logical_width;
    uint32_t previous_height = window->confirmed.logical_height;
    bool previous_maximized = window->confirmed.maximized;
    bool previous_client_decoration = native->client_decoration;
    bool client_decoration = window->requested.decorated &&
        !native->pending_server_decoration && !native->pending_fullscreen;
    if (client_decoration != previous_client_decoration) {
        if (native->content_subsurface != NULL) {
            wl_subsurface_destroy(native->content_subsurface);
            native->content_subsurface = NULL;
        }
        if (native->content_surface != NULL) {
            wl_surface_destroy(native->content_surface);
            native->content_surface = NULL;
        }
        if (native->buffer != NULL) {
            wl_buffer_destroy(native->buffer);
            native->buffer = NULL;
        }
        if (native->decoration_buffer != NULL) {
            wl_buffer_destroy(native->decoration_buffer);
            native->decoration_buffer = NULL;
        }
        if (client_decoration) {
            struct sulfur_wayland_context *context = window->context->native;
            if (context->subcompositor == NULL) {
                native->presentation_status = SULFUR_STATUS_UNSUPPORTED;
                native->configured = true;
                return;
            }
            native->content_surface = wl_compositor_create_surface(context->compositor);
            if (native->content_surface != NULL) {
                native->content_subsurface = wl_subcompositor_get_subsurface(
                    context->subcompositor, native->content_surface, native->surface);
            }
            if (native->content_subsurface == NULL) {
                native->presentation_status = SULFUR_STATUS_INITIALIZATION_FAILED;
                native->configured = true;
                return;
            }
        }
        native->client_decoration = client_decoration;
    }
    uint32_t border = client_decoration && !native->pending_maximized
        ? DECORATION_BORDER : 0U;
    if (native->content_subsurface != NULL) {
        wl_subsurface_set_position(native->content_subsurface, (int32_t)border,
                                   DECORATION_TITLE);
    }
    uint32_t extra_width = 2U * border;
    uint32_t extra_height = client_decoration ? DECORATION_TITLE + border : 0U;
    uint32_t content_width = native->pending_width > extra_width
        ? native->pending_width - extra_width : 0U;
    uint32_t content_height = native->pending_height > extra_height
        ? native->pending_height - extra_height : 0U;
    sulfur_window_configure(window, content_width, content_height,
                            native->pending_fullscreen, native->pending_maximized);
    if (client_decoration != previous_client_decoration ||
        previous_maximized != window->confirmed.maximized) {
        set_size_limits(window);
    }
    uint64_t outer_width = (uint64_t)window->confirmed.logical_width + extra_width;
    uint64_t outer_height = (uint64_t)window->confirmed.logical_height + extra_height;
    if (outer_width > INT32_MAX || outer_height > INT32_MAX) {
        native->presentation_status = SULFUR_STATUS_INVALID_RANGE;
        native->configured = true;
        return;
    }
    native->outer_width = (uint32_t)outer_width;
    native->outer_height = (uint32_t)outer_height;
    window->confirmed.decorated = (native->pending_server_decoration || client_decoration) &&
        !native->pending_fullscreen;
    window->confirmed.outer_width = native->pending_server_decoration ? 0U
        : native->outer_width;
    window->confirmed.outer_height = native->pending_server_decoration ? 0U
        : native->outer_height;
    xdg_surface_set_window_geometry(xdg_surface, 0, 0,
                                    (int32_t)native->outer_width,
                                    (int32_t)native->outer_height);
    native->configured = true;
    bool size_changed = previous_width != window->confirmed.logical_width ||
        previous_height != window->confirmed.logical_height;
    if (client_decoration && native->decoration_buffer != NULL &&
        (size_changed || previous_maximized != window->confirmed.maximized)) {
        native->presentation_status = redraw_decoration(window);
        if (native->presentation_status != SULFUR_STATUS_SUCCESS) {
            return;
        }
    }
    if (window->confirmed.visible && (size_changed ||
                                      previous_client_decoration != client_decoration)) {
        native->presentation_status = sulfur_window_wayland_present_solid(
            window, native->red, native->green, native->blue);
    }
}

static const struct xdg_surface_listener xdg_surface_listener = {
    .configure = xdg_surface_configure_event,
};

static void toplevel_configure(void *data, struct xdg_toplevel *toplevel,
                               int32_t width, int32_t height, struct wl_array *states)
{
    (void)toplevel;
    sulfur_window *window = data;
    struct sulfur_wayland_window *native = window->native;
    native->pending_width = width > 0 ? (uint32_t)width : 0U;
    native->pending_height = height > 0 ? (uint32_t)height : 0U;
    native->pending_fullscreen = false;
    native->pending_maximized = false;
    for (size_t i = 0U; i < states->size / sizeof(uint32_t); ++i) {
        uint32_t state = ((uint32_t *)states->data)[i];
        if (state == XDG_TOPLEVEL_STATE_FULLSCREEN) {
            native->pending_fullscreen = true;
        }
        if (state == XDG_TOPLEVEL_STATE_MAXIMIZED) {
            native->pending_maximized = true;
        }
    }
}

static void toplevel_close(void *data, struct xdg_toplevel *toplevel)
{
    (void)toplevel;
    sulfur_window *window = data;
    (void)sulfur_window_request_close(window);
}

static void toplevel_configure_bounds(void *data, struct xdg_toplevel *toplevel,
                                      int32_t width, int32_t height)
{
    (void)data;
    (void)toplevel;
    (void)width;
    (void)height;
}

static void toplevel_wm_capabilities(void *data, struct xdg_toplevel *toplevel,
                                     struct wl_array *capabilities)
{
    (void)toplevel;
    sulfur_window *window = data;
    struct sulfur_wayland_window *native = window->native;
    native->can_maximize = false;
    native->can_minimize = false;
    for (size_t i = 0U; i < capabilities->size / sizeof(uint32_t); ++i) {
        uint32_t capability = ((uint32_t *)capabilities->data)[i];
        if (capability == XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE) {
            native->can_maximize = true;
        } else if (capability == XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE) {
            native->can_minimize = true;
        }
    }
    if (native->decoration_buffer != NULL) {
        native->presentation_status = redraw_decoration(window);
    }
}

static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = toplevel_configure,
    .close = toplevel_close,
    .configure_bounds = toplevel_configure_bounds,
    .wm_capabilities = toplevel_wm_capabilities,
};

static void keyboard_keymap(void *data, struct wl_keyboard *keyboard, uint32_t format,
                            int32_t fd, uint32_t size)
{
    (void)data;
    (void)keyboard;
    (void)format;
    (void)size;
    if (fd >= 0) {
        close(fd);
    }
}

static void keyboard_focus(void *data, struct wl_surface *surface, bool focused)
{
    struct sulfur_wayland_context *context = data;
    for (size_t i = 0U; i < context->owner->window_count; ++i) {
        sulfur_window *window = context->owner->windows[i];
        struct sulfur_wayland_window *native = window->native;
        if ((native->surface == surface || native->content_surface == surface) &&
            native->focused != focused) {
            native->focused = focused;
            if (native->client_decoration) {
                native->presentation_status = redraw_decoration(window);
            }
            break;
        }
    }
}

static void keyboard_enter(void *data, struct wl_keyboard *keyboard, uint32_t serial,
                           struct wl_surface *surface, struct wl_array *keys)
{
    (void)keyboard;
    (void)serial;
    (void)keys;
    keyboard_focus(data, surface, true);
}

static void keyboard_leave(void *data, struct wl_keyboard *keyboard, uint32_t serial,
                           struct wl_surface *surface)
{
    (void)keyboard;
    (void)serial;
    keyboard_focus(data, surface, false);
}

static void keyboard_key(void *data, struct wl_keyboard *keyboard, uint32_t serial,
                         uint32_t time, uint32_t key, uint32_t state)
{
    (void)data;
    (void)keyboard;
    (void)serial;
    (void)time;
    (void)key;
    (void)state;
}

static void keyboard_modifiers(void *data, struct wl_keyboard *keyboard, uint32_t serial,
                               uint32_t depressed, uint32_t latched, uint32_t locked,
                               uint32_t group)
{
    (void)data;
    (void)keyboard;
    (void)serial;
    (void)depressed;
    (void)latched;
    (void)locked;
    (void)group;
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *keyboard,
                                 int32_t rate, int32_t delay)
{
    (void)data;
    (void)keyboard;
    (void)rate;
    (void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
    .keymap = keyboard_keymap,
    .enter = keyboard_enter,
    .leave = keyboard_leave,
    .key = keyboard_key,
    .modifiers = keyboard_modifiers,
    .repeat_info = keyboard_repeat_info,
};

static enum decoration_target target_at(const sulfur_window *window, int32_t x,
                                        int32_t y, uint32_t *resize_edge)
{
    const struct sulfur_wayland_window *native = window->native;
    int32_t width = (int32_t)native->outer_width;
    int32_t height = (int32_t)native->outer_height;
    *resize_edge = XDG_TOPLEVEL_RESIZE_EDGE_NONE;
    if (!native->client_decoration || x < 0 || y < 0 || x >= width || y >= height) {
        return DECORATION_TARGET_NONE;
    }
    if (window->confirmed.resizable && !window->confirmed.maximized) {
        bool left = x < DECORATION_BORDER;
        bool right = x >= width - DECORATION_BORDER;
        bool top = y < DECORATION_BORDER;
        bool bottom = y >= height - DECORATION_BORDER;
        if (top && left) {
            *resize_edge = XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT;
        } else if (top && right) {
            *resize_edge = XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT;
        } else if (bottom && left) {
            *resize_edge = XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT;
        } else if (bottom && right) {
            *resize_edge = XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT;
        } else if (top) {
            *resize_edge = XDG_TOPLEVEL_RESIZE_EDGE_TOP;
        } else if (bottom) {
            *resize_edge = XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
        } else if (left) {
            *resize_edge = XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
        } else if (right) {
            *resize_edge = XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
        }
    }
    if (*resize_edge != XDG_TOPLEVEL_RESIZE_EDGE_NONE || y >= DECORATION_TITLE) {
        return DECORATION_TARGET_NONE;
    }
    int32_t right = width - (window->confirmed.maximized ? 0 : DECORATION_BORDER);
    if (x >= right - DECORATION_BUTTON) {
        return DECORATION_TARGET_CLOSE;
    }
    if (x >= right - 2 * DECORATION_BUTTON && native->can_maximize &&
        window->confirmed.resizable) {
        return DECORATION_TARGET_MAXIMIZE;
    }
    if (x >= right - 3 * DECORATION_BUTTON && native->can_minimize) {
        return DECORATION_TARGET_MINIMIZE;
    }
    return DECORATION_TARGET_TITLE;
}

static void update_hover(struct sulfur_wayland_context *context)
{
    sulfur_window *window = context->pointer_window;
    if (window == NULL) {
        return;
    }
    struct sulfur_wayland_window *native = window->native;
    uint32_t edge = XDG_TOPLEVEL_RESIZE_EDGE_NONE;
    enum decoration_target target = target_at(window, context->pointer_x,
                                               context->pointer_y, &edge);
    if (context->cursor_device != NULL) {
        uint32_t shape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
        switch (edge) {
        case XDG_TOPLEVEL_RESIZE_EDGE_TOP:
        case XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM:
            shape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE;
            break;
        case XDG_TOPLEVEL_RESIZE_EDGE_LEFT:
        case XDG_TOPLEVEL_RESIZE_EDGE_RIGHT:
            shape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE;
            break;
        case XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT:
        case XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT:
            shape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NWSE_RESIZE;
            break;
        case XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT:
        case XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT:
            shape = WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NESW_RESIZE;
            break;
        default:
            break;
        }
        wp_cursor_shape_device_v1_set_shape(context->cursor_device,
                                             context->pointer_serial, shape);
    }
    if (native->hovered_target != target) {
        native->hovered_target = target;
        native->presentation_status = redraw_decoration(window);
    }
}

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
                          struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y)
{
    (void)pointer;
    struct sulfur_wayland_context *context = data;
    context->pointer_window = NULL;
    context->pointer_serial = serial;
    context->pointer_x = wl_fixed_to_int(x);
    context->pointer_y = wl_fixed_to_int(y);
    for (size_t i = 0U; i < context->owner->window_count; ++i) {
        sulfur_window *window = context->owner->windows[i];
        struct sulfur_wayland_window *native = window->native;
        if (native->client_decoration && native->surface == surface) {
            context->pointer_window = window;
            update_hover(context);
            return;
        }
    }
    if (context->cursor_device != NULL) {
        wp_cursor_shape_device_v1_set_shape(context->cursor_device, serial,
                                             WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
    }
}

static void pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
                          struct wl_surface *surface)
{
    (void)pointer;
    (void)serial;
    (void)surface;
    struct sulfur_wayland_context *context = data;
    if (context->pointer_window != NULL) {
        struct sulfur_wayland_window *native = context->pointer_window->native;
        native->hovered_target = DECORATION_TARGET_NONE;
        native->pressed = false;
        native->presentation_status = redraw_decoration(context->pointer_window);
        context->pointer_window = NULL;
    }
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
                           wl_fixed_t x, wl_fixed_t y)
{
    (void)pointer;
    (void)time;
    struct sulfur_wayland_context *context = data;
    context->pointer_x = wl_fixed_to_int(x);
    context->pointer_y = wl_fixed_to_int(y);
    update_hover(context);
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial,
                           uint32_t time, uint32_t button, uint32_t state)
{
    (void)pointer;
    struct sulfur_wayland_context *context = data;
    sulfur_window *window = context->pointer_window;
    if (window == NULL || button != BTN_LEFT) {
        return;
    }
    struct sulfur_wayland_window *native = window->native;
    uint32_t edge = XDG_TOPLEVEL_RESIZE_EDGE_NONE;
    enum decoration_target target = target_at(window, context->pointer_x,
                                               context->pointer_y, &edge);
    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        if (edge != XDG_TOPLEVEL_RESIZE_EDGE_NONE) {
            xdg_toplevel_resize(native->toplevel, context->seat, serial, edge);
        } else if (target == DECORATION_TARGET_TITLE) {
            uint32_t interval = time - native->last_title_click_time;
            int32_t dx = context->pointer_x - native->last_title_click_x;
            int32_t dy = context->pointer_y - native->last_title_click_y;
            if (native->last_title_click_time != 0U && interval < 400U &&
                dx >= -5 && dx <= 5 && dy >= -5 && dy <= 5 &&
                native->can_maximize && window->confirmed.resizable) {
                (void)sulfur_window_set_maximized(window, !window->confirmed.maximized);
                native->last_title_click_time = 0U;
            } else {
                xdg_toplevel_move(native->toplevel, context->seat, serial);
                native->last_title_click_time = time;
                native->last_title_click_x = context->pointer_x;
                native->last_title_click_y = context->pointer_y;
            }
        } else if (target != DECORATION_TARGET_NONE) {
            native->pressed = true;
            native->pressed_target = target;
            native->presentation_status = redraw_decoration(window);
        }
    } else if (native->pressed) {
        enum decoration_target pressed = native->pressed_target;
        native->pressed = false;
        native->pressed_target = DECORATION_TARGET_NONE;
        native->presentation_status = redraw_decoration(window);
        if (pressed == target) {
            if (pressed == DECORATION_TARGET_CLOSE) {
                (void)sulfur_window_request_close(window);
            } else if (pressed == DECORATION_TARGET_MINIMIZE) {
                (void)sulfur_window_request_minimize(window);
            } else if (pressed == DECORATION_TARGET_MAXIMIZE) {
                (void)sulfur_window_set_maximized(window, !window->confirmed.maximized);
            }
        }
    }
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time,
                         uint32_t axis, wl_fixed_t value)
{
    (void)data;
    (void)pointer;
    (void)time;
    (void)axis;
    (void)value;
}

static void pointer_frame(void *data, struct wl_pointer *pointer)
{
    (void)data;
    (void)pointer;
}

static void pointer_axis_source(void *data, struct wl_pointer *pointer, uint32_t source)
{
    (void)data;
    (void)pointer;
    (void)source;
}

static void pointer_axis_stop(void *data, struct wl_pointer *pointer,
                              uint32_t time, uint32_t axis)
{
    (void)data;
    (void)pointer;
    (void)time;
    (void)axis;
}

static void pointer_axis_discrete(void *data, struct wl_pointer *pointer,
                                  uint32_t axis, int32_t discrete)
{
    (void)data;
    (void)pointer;
    (void)axis;
    (void)discrete;
}

static const struct wl_pointer_listener pointer_listener = {
    .enter = pointer_enter,
    .leave = pointer_leave,
    .motion = pointer_motion,
    .button = pointer_button,
    .axis = pointer_axis,
    .frame = pointer_frame,
    .axis_source = pointer_axis_source,
    .axis_stop = pointer_axis_stop,
    .axis_discrete = pointer_axis_discrete,
};

sulfur_status sulfur_window_wayland_create(sulfur_window *window,
                                           const sulfur_window_config *config)
{
    struct sulfur_wayland_context *context = window->context->native;
    if (context == NULL || context->compositor == NULL || context->wm_base == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    struct sulfur_wayland_window *native = calloc(1U, sizeof(*native));
    if (native == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    window->native = native;
    native->can_maximize = true;
    native->can_minimize = true;
    native->surface = wl_compositor_create_surface(context->compositor);
    if (native->surface == NULL ||
        wl_surface_add_listener(native->surface, &surface_listener, window) < 0) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    native->xdg_surface = xdg_wm_base_get_xdg_surface(context->wm_base, native->surface);
    if (native->xdg_surface == NULL ||
        xdg_surface_add_listener(native->xdg_surface, &xdg_surface_listener, window) < 0) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    native->toplevel = xdg_surface_get_toplevel(native->xdg_surface);
    if (native->toplevel == NULL ||
        xdg_toplevel_add_listener(native->toplevel, &toplevel_listener, window) < 0) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (context->decoration_manager != NULL) {
        native->decoration = zxdg_decoration_manager_v1_get_toplevel_decoration(
            context->decoration_manager, native->toplevel);
        if (native->decoration == NULL ||
            zxdg_toplevel_decoration_v1_add_listener(native->decoration,
                                                      &decoration_listener, window) < 0) {
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        zxdg_toplevel_decoration_v1_set_mode(native->decoration,
            config->decorated ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
                              : ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
    }
    xdg_toplevel_set_title(native->toplevel, config->title);
    set_size_limits(window);
    if (config->fullscreen) {
        xdg_toplevel_set_fullscreen(native->toplevel, NULL);
    }
    if (config->maximized) {
        xdg_toplevel_set_maximized(native->toplevel);
    }
    window->confirmed.fullscreen = false;
    window->confirmed.maximized = false;
    wl_surface_commit(native->surface);
    while (!native->configured) {
        if (wl_display_dispatch(context->display) < 0) {
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if (native->decoration != NULL && !native->decoration_configured) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (native->presentation_status != SULFUR_STATUS_SUCCESS) {
        return native->presentation_status;
    }
    if (config->visible) {
        return sulfur_window_wayland_present_solid(window, 32U, 32U, 32U);
    }
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_window_wayland_destroy(sulfur_window *window)
{
    if (window == NULL || window->native == NULL) {
        return;
    }
    struct sulfur_wayland_window *native = window->native;
    struct sulfur_wayland_context *context = window->context->native;
    if (context != NULL && context->pointer_window == window) {
        context->pointer_window = NULL;
    }
    if (native->buffer != NULL) {
        wl_buffer_destroy(native->buffer);
    }
    if (native->decoration_buffer != NULL) {
        wl_buffer_destroy(native->decoration_buffer);
    }
    if (native->content_subsurface != NULL) {
        wl_subsurface_destroy(native->content_subsurface);
    }
    if (native->content_surface != NULL) {
        wl_surface_destroy(native->content_surface);
    }
    free(native->title_mask);
    if (native->decoration != NULL) {
        zxdg_toplevel_decoration_v1_destroy(native->decoration);
    }
    if (native->toplevel != NULL) {
        xdg_toplevel_destroy(native->toplevel);
    }
    if (native->xdg_surface != NULL) {
        xdg_surface_destroy(native->xdg_surface);
    }
    if (native->surface != NULL) {
        wl_surface_destroy(native->surface);
    }
    free(native);
    window->native = NULL;
}

static sulfur_status dispatch_events(sulfur_window_context *context, int timeout)
{
    struct sulfur_wayland_context *native = context->native;
    if (native == NULL || native->display == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    while (wl_display_prepare_read(native->display) != 0) {
        if (wl_display_dispatch_pending(native->display) < 0) {
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
        for (size_t i = 0U; i < context->window_count; ++i) {
            struct sulfur_wayland_window *window = context->windows[i]->native;
            if (window->presentation_status != SULFUR_STATUS_SUCCESS) {
                return window->presentation_status;
            }
        }
    }
    struct pollfd descriptor = {.fd = wl_display_get_fd(native->display), .events = POLLIN};
    if (wl_display_flush(native->display) < 0) {
        if (errno == EAGAIN) {
            descriptor.events |= POLLOUT;
        } else {
            wl_display_cancel_read(native->display);
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    int result = poll(&descriptor, 1U, timeout);
    if (result <= 0) {
        wl_display_cancel_read(native->display);
        return result == 0 || errno == EINTR ? SULFUR_STATUS_SUCCESS
                                             : SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if ((descriptor.revents & POLLOUT) != 0) {
        if (wl_display_flush(native->display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(native->display);
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if ((descriptor.revents & POLLIN) == 0) {
        wl_display_cancel_read(native->display);
        return SULFUR_STATUS_SUCCESS;
    }
    if (wl_display_read_events(native->display) < 0 ||
        wl_display_dispatch_pending(native->display) < 0) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    for (size_t i = 0U; i < context->window_count; ++i) {
        struct sulfur_wayland_window *window = context->windows[i]->native;
        if (window->presentation_status != SULFUR_STATUS_SUCCESS) {
            return window->presentation_status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_wayland_poll(sulfur_window_context *context)
{
    return dispatch_events(context, 0);
}

sulfur_status sulfur_window_wayland_wait(sulfur_window_context *context)
{
    return dispatch_events(context, -1);
}

static sulfur_status flush_window(sulfur_window *window)
{
    struct sulfur_wayland_context *context = window->context->native;
    if (wl_display_flush(context->display) < 0 && errno != EAGAIN) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_wayland_set_title(sulfur_window *window)
{
    struct sulfur_wayland_window *native = window->native;
    xdg_toplevel_set_title(native->toplevel, window->requested.title);
    if (native->client_decoration && native->decoration_buffer != NULL) {
        sulfur_status status = redraw_decoration(window);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return flush_window(window);
}

sulfur_status sulfur_window_wayland_set_resizable(sulfur_window *window)
{
    struct sulfur_wayland_window *native = window->native;
    set_size_limits(window);
    wl_surface_commit(native->surface);
    if (native->client_decoration && native->decoration_buffer != NULL) {
        sulfur_status status = redraw_decoration(window);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return flush_window(window);
}

sulfur_status sulfur_window_wayland_set_fullscreen(sulfur_window *window)
{
    struct sulfur_wayland_window *native = window->native;
    if (window->requested.fullscreen) {
        xdg_toplevel_set_fullscreen(native->toplevel, NULL);
    } else {
        xdg_toplevel_unset_fullscreen(native->toplevel);
    }
    return flush_window(window);
}

sulfur_status sulfur_window_wayland_set_maximized(sulfur_window *window)
{
    struct sulfur_wayland_window *native = window->native;
    if (window->requested.maximized) {
        xdg_toplevel_set_maximized(native->toplevel);
    } else {
        xdg_toplevel_unset_maximized(native->toplevel);
    }
    return flush_window(window);
}

sulfur_status sulfur_window_wayland_minimize(sulfur_window *window)
{
    struct sulfur_wayland_window *native = window->native;
    xdg_toplevel_set_minimized(native->toplevel);
    return flush_window(window);
}

struct decoration_image {
    uint32_t *pixels;
    size_t length;
    struct wl_buffer *buffer;
};

static sulfur_status create_image(struct sulfur_wayland_context *context,
                                  uint32_t width, uint32_t height,
                                  struct decoration_image *image);

struct decoration_canvas {
    uint32_t *pixels;
    uint32_t width;
    uint32_t height;
    uint32_t scale;
};

static float clamp_unit(float value)
{
    return value < 0.0f ? 0.0f : value > 1.0f ? 1.0f : value;
}

static void blend_pixel(struct decoration_canvas *canvas, uint32_t x, uint32_t y,
                        uint32_t color, float coverage)
{
    if (x >= canvas->width || y >= canvas->height) {
        return;
    }
    uint32_t alpha = (uint32_t)(clamp_unit(coverage) * 255.0f + 0.5f);
    if (alpha == 0U) {
        return;
    }
    uint32_t *pixel = &canvas->pixels[(size_t)y * canvas->width + x];
    uint32_t prior = *pixel;
    uint32_t red = (((color >> 16U) & 255U) * alpha +
                    ((prior >> 16U) & 255U) * (255U - alpha) + 127U) / 255U;
    uint32_t green = (((color >> 8U) & 255U) * alpha +
                      ((prior >> 8U) & 255U) * (255U - alpha) + 127U) / 255U;
    uint32_t blue = ((color & 255U) * alpha + (prior & 255U) * (255U - alpha)
                     + 127U) / 255U;
    *pixel = (red << 16U) | (green << 8U) | blue;
}

static void fill_canvas(struct decoration_canvas *canvas, uint32_t color)
{
    for (size_t i = 0U; i < (size_t)canvas->width * canvas->height; ++i) {
        canvas->pixels[i] = color;
    }
}

static void fill_rect(struct decoration_canvas *canvas, float x, float y,
                      float width, float height, uint32_t color)
{
    int32_t left = (int32_t)floorf(x * canvas->scale);
    int32_t top = (int32_t)floorf(y * canvas->scale);
    int32_t right = (int32_t)ceilf((x + width) * canvas->scale);
    int32_t bottom = (int32_t)ceilf((y + height) * canvas->scale);
    if (left < 0) {
        left = 0;
    }
    if (top < 0) {
        top = 0;
    }
    if (right > (int32_t)canvas->width) {
        right = (int32_t)canvas->width;
    }
    if (bottom > (int32_t)canvas->height) {
        bottom = (int32_t)canvas->height;
    }
    for (int32_t row = top; row < bottom; ++row) {
        for (int32_t column = left; column < right; ++column) {
            blend_pixel(canvas, (uint32_t)column, (uint32_t)row, color, 1.0f);
        }
    }
}

static void fill_rounded_rect(struct decoration_canvas *canvas, float x, float y,
                              float width, float height, float radius, uint32_t color)
{
    float scale = (float)canvas->scale;
    float left = x * scale;
    float top = y * scale;
    float right = (x + width) * scale;
    float bottom = (y + height) * scale;
    float corner = radius * scale;
    int32_t first_x = (int32_t)floorf(left);
    int32_t first_y = (int32_t)floorf(top);
    int32_t last_x = (int32_t)ceilf(right);
    int32_t last_y = (int32_t)ceilf(bottom);
    if (first_x < 0) {
        first_x = 0;
    }
    if (first_y < 0) {
        first_y = 0;
    }
    if (last_x > (int32_t)canvas->width) {
        last_x = (int32_t)canvas->width;
    }
    if (last_y > (int32_t)canvas->height) {
        last_y = (int32_t)canvas->height;
    }
    float center_x = (left + right) * 0.5f;
    float center_y = (top + bottom) * 0.5f;
    float half_width = (right - left) * 0.5f - corner;
    float half_height = (bottom - top) * 0.5f - corner;
    for (int32_t row = first_y; row < last_y; ++row) {
        for (int32_t column = first_x; column < last_x; ++column) {
            float dx = fabsf((float)column + 0.5f - center_x) - half_width;
            float dy = fabsf((float)row + 0.5f - center_y) - half_height;
            float outside_x = fmaxf(dx, 0.0f);
            float outside_y = fmaxf(dy, 0.0f);
            float distance = sqrtf(outside_x * outside_x + outside_y * outside_y) +
                fminf(fmaxf(dx, dy), 0.0f) - corner;
            blend_pixel(canvas, (uint32_t)column, (uint32_t)row, color,
                        0.5f - distance);
        }
    }
}

static void stroke_line(struct decoration_canvas *canvas, float x1, float y1,
                        float x2, float y2, float thickness, uint32_t color)
{
    float scale = (float)canvas->scale;
    x1 *= scale;
    y1 *= scale;
    x2 *= scale;
    y2 *= scale;
    float radius = thickness * scale * 0.5f;
    int32_t left = (int32_t)floorf(fminf(x1, x2) - radius - 1.0f);
    int32_t top = (int32_t)floorf(fminf(y1, y2) - radius - 1.0f);
    int32_t right = (int32_t)ceilf(fmaxf(x1, x2) + radius + 1.0f);
    int32_t bottom = (int32_t)ceilf(fmaxf(y1, y2) + radius + 1.0f);
    if (left < 0) {
        left = 0;
    }
    if (top < 0) {
        top = 0;
    }
    if (right > (int32_t)canvas->width) {
        right = (int32_t)canvas->width;
    }
    if (bottom > (int32_t)canvas->height) {
        bottom = (int32_t)canvas->height;
    }
    float length_squared = (x2 - x1) * (x2 - x1) + (y2 - y1) * (y2 - y1);
    for (int32_t row = top; row < bottom; ++row) {
        for (int32_t column = left; column < right; ++column) {
            float px = (float)column + 0.5f - x1;
            float py = (float)row + 0.5f - y1;
            float t = length_squared > 0.0f
                ? clamp_unit((px * (x2 - x1) + py * (y2 - y1)) / length_squared) : 0.0f;
            float dx = px - t * (x2 - x1);
            float dy = py - t * (y2 - y1);
            float distance = sqrtf(dx * dx + dy * dy);
            blend_pixel(canvas, (uint32_t)column, (uint32_t)row, color,
                        radius + 0.5f - distance);
        }
    }
}

static void stroke_rect(struct decoration_canvas *canvas, float x, float y,
                        float width, float height, float thickness, uint32_t color)
{
    stroke_line(canvas, x, y, x + width, y, thickness, color);
    stroke_line(canvas, x + width, y, x + width, y + height, thickness, color);
    stroke_line(canvas, x + width, y + height, x, y + height, thickness, color);
    stroke_line(canvas, x, y + height, x, y, thickness, color);
}

static uint16_t font_u16(const struct title_font *font, size_t offset)
{
    if (offset > font->size || font->size - offset < 2U) {
        return 0U;
    }
    return (uint16_t)((uint16_t)font->data[offset] << 8U | font->data[offset + 1U]);
}

static uint32_t font_u32(const struct title_font *font, size_t offset)
{
    if (offset > font->size || font->size - offset < 4U) {
        return 0U;
    }
    return (uint32_t)font->data[offset] << 24U |
           (uint32_t)font->data[offset + 1U] << 16U |
           (uint32_t)font->data[offset + 2U] << 8U |
           font->data[offset + 3U];
}

static bool font_parse(struct title_font *font)
{
    if (font->size < 12U || font_u32(font, 0U) != 0x00010000U) {
        return false;
    }
    uint16_t table_count = font_u16(font, 4U);
    if (table_count > (font->size - 12U) / 16U) {
        return false;
    }
    uint32_t head = 0U;
    uint32_t hhea = 0U;
    uint32_t maxp = 0U;
    uint32_t cmap = 0U;
    uint32_t cmap_length = 0U;
    uint32_t hmtx_length = 0U;
    for (uint16_t i = 0U; i < table_count; ++i) {
        size_t record = 12U + (size_t)i * 16U;
        uint32_t tag = font_u32(font, record);
        uint32_t offset = font_u32(font, record + 8U);
        uint32_t length = font_u32(font, record + 12U);
        if (offset > font->size || length > font->size - offset) {
            return false;
        }
        if (tag == 0x68656164U) {
            head = offset;
        } else if (tag == 0x68686561U) {
            hhea = offset;
        } else if (tag == 0x6d617870U) {
            maxp = offset;
        } else if (tag == 0x636d6170U) {
            cmap = offset;
            cmap_length = length;
        } else if (tag == 0x676c7966U) {
            font->glyf = offset;
            font->glyf_length = length;
        } else if (tag == 0x6c6f6361U) {
            font->loca = offset;
            font->loca_length = length;
        } else if (tag == 0x686d7478U) {
            font->hmtx = offset;
            hmtx_length = length;
        }
    }
    if (head == 0U || hhea == 0U || maxp == 0U || cmap == 0U ||
        font->glyf == 0U || font->loca == 0U || font->hmtx == 0U ||
        head + 54U > font->size || hhea + 36U > font->size ||
        maxp + 6U > font->size || cmap_length < 4U) {
        return false;
    }
    font->units_per_em = font_u16(font, head + 18U);
    font->short_loca = font_u16(font, head + 50U) == 0U;
    font->ascent = (int16_t)font_u16(font, hhea + 4U);
    font->descent = (int16_t)font_u16(font, hhea + 6U);
    font->metric_count = font_u16(font, hhea + 34U);
    font->glyph_count = font_u16(font, maxp + 4U);
    size_t loca_entry = font->short_loca ? 2U : 4U;
    if (font->units_per_em == 0U || font->glyph_count == 0U ||
        font->metric_count == 0U || font->metric_count > font->glyph_count ||
        font->loca_length < ((size_t)font->glyph_count + 1U) * loca_entry ||
        hmtx_length < (size_t)font->metric_count * 4U) {
        return false;
    }
    uint16_t encoding_count = font_u16(font, cmap + 2U);
    if (encoding_count > (cmap_length - 4U) / 8U) {
        return false;
    }
    for (uint16_t i = 0U; i < encoding_count; ++i) {
        size_t record = (size_t)cmap + 4U + (size_t)i * 8U;
        uint16_t platform = font_u16(font, record);
        uint16_t encoding = font_u16(font, record + 2U);
        uint32_t offset = font_u32(font, record + 4U);
        if ((platform == 3U && encoding == 1U) || platform == 0U) {
            size_t subtable = (size_t)cmap + offset;
            if (offset < cmap_length && subtable + 16U <= font->size &&
                font_u16(font, subtable) == 4U &&
                font_u16(font, subtable + 2U) <= cmap_length - offset) {
                font->cmap = (uint32_t)subtable;
                return true;
            }
        }
    }
    return false;
}

static bool font_load(struct title_font *font)
{
    static const char *const paths[] = {
        "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/NotoSans-Regular.ttf",
    };
    for (size_t i = 0U; i < sizeof(paths) / sizeof(paths[0]); ++i) {
        FILE *file = fopen(paths[i], "rb");
        if (file == NULL) {
            continue;
        }
        if (fseek(file, 0, SEEK_END) != 0) {
            fclose(file);
            continue;
        }
        long length = ftell(file);
        if (length <= 0L || length > 16L * 1024L * 1024L ||
            fseek(file, 0, SEEK_SET) != 0) {
            fclose(file);
            continue;
        }
        font->data = malloc((size_t)length);
        if (font->data == NULL) {
            fclose(file);
            return false;
        }
        font->size = (size_t)length;
        size_t read_bytes = fread(font->data, 1U, font->size, file);
        fclose(file);
        if (read_bytes == font->size && font_parse(font)) {
            return true;
        }
        free(font->data);
        *font = (struct title_font){0};
    }
    return false;
}

static uint16_t font_glyph(const struct title_font *font, uint32_t codepoint)
{
    if (codepoint > UINT16_MAX) {
        return 0U;
    }
    size_t cmap = font->cmap;
    uint16_t segment_count = font_u16(font, cmap + 6U) / 2U;
    size_t end_codes = cmap + 14U;
    size_t start_codes = end_codes + (size_t)segment_count * 2U + 2U;
    size_t deltas = start_codes + (size_t)segment_count * 2U;
    size_t ranges = deltas + (size_t)segment_count * 2U;
    size_t cmap_end = cmap + font_u16(font, cmap + 2U);
    if (segment_count == 0U || ranges + (size_t)segment_count * 2U > cmap_end) {
        return 0U;
    }
    for (uint16_t i = 0U; i < segment_count; ++i) {
        uint16_t end = font_u16(font, end_codes + (size_t)i * 2U);
        if (codepoint > end) {
            continue;
        }
        uint16_t start = font_u16(font, start_codes + (size_t)i * 2U);
        if (codepoint < start) {
            return 0U;
        }
        uint16_t delta = font_u16(font, deltas + (size_t)i * 2U);
        size_t range_address = ranges + (size_t)i * 2U;
        uint16_t range = font_u16(font, range_address);
        uint16_t glyph = range == 0U ? (uint16_t)codepoint :
            font_u16(font, range_address + range + (codepoint - start) * 2U);
        if (glyph == 0U) {
            return 0U;
        }
        glyph = (uint16_t)(glyph + delta);
        return glyph < font->glyph_count ? glyph : 0U;
    }
    return 0U;
}

static uint16_t font_advance(const struct title_font *font, uint16_t glyph)
{
    uint16_t metric = glyph < font->metric_count ? glyph : font->metric_count - 1U;
    return font_u16(font, font->hmtx + (size_t)metric * 4U);
}

struct glyph_point {
    float x;
    float y;
    uint8_t flags;
};

struct glyph_edge {
    float x1;
    float y1;
    float x2;
    float y2;
};

struct glyph_outline {
    struct glyph_edge *edges;
    size_t count;
    size_t capacity;
};

struct glyph_transform {
    float xx;
    float xy;
    float yx;
    float yy;
    float dx;
    float dy;
};

static bool add_glyph_edge(struct glyph_outline *outline,
                           struct glyph_transform transform,
                           float x1, float y1, float x2, float y2)
{
    if (outline->count == outline->capacity) {
        size_t capacity = outline->capacity == 0U ? 128U : outline->capacity * 2U;
        if (capacity > 32768U) {
            return false;
        }
        struct glyph_edge *edges = realloc(outline->edges, capacity * sizeof(*edges));
        if (edges == NULL) {
            return false;
        }
        outline->edges = edges;
        outline->capacity = capacity;
    }
    outline->edges[outline->count++] = (struct glyph_edge){
        .x1 = transform.xx * x1 + transform.xy * y1 + transform.dx,
        .y1 = transform.yx * x1 + transform.yy * y1 + transform.dy,
        .x2 = transform.xx * x2 + transform.xy * y2 + transform.dx,
        .y2 = transform.yx * x2 + transform.yy * y2 + transform.dy,
    };
    return true;
}

static bool add_glyph_curve(struct glyph_outline *outline,
                            struct glyph_transform transform,
                            struct glyph_point start, struct glyph_point control,
                            struct glyph_point end)
{
    float previous_x = start.x;
    float previous_y = start.y;
    for (uint32_t step = 1U; step <= 12U; ++step) {
        float t = (float)step / 12.0f;
        float opposite = 1.0f - t;
        float x = opposite * opposite * start.x + 2.0f * opposite * t * control.x +
                  t * t * end.x;
        float y = opposite * opposite * start.y + 2.0f * opposite * t * control.y +
                  t * t * end.y;
        if (!add_glyph_edge(outline, transform, previous_x, previous_y, x, y)) {
            return false;
        }
        previous_x = x;
        previous_y = y;
    }
    return true;
}

static struct glyph_point midpoint(struct glyph_point first, struct glyph_point second)
{
    return (struct glyph_point){
        .x = (first.x + second.x) * 0.5f,
        .y = (first.y + second.y) * 0.5f,
        .flags = 1U,
    };
}

static bool flatten_contour(struct glyph_outline *outline,
                            struct glyph_transform transform,
                            const struct glyph_point *points,
                            uint16_t first, uint16_t count)
{
    struct glyph_point start = points[first];
    struct glyph_point last = points[first + count - 1U];
    struct glyph_point current = (start.flags & 1U) != 0U ? start :
        (last.flags & 1U) != 0U ? last : midpoint(start, last);
    uint16_t index = (start.flags & 1U) != 0U ? 1U : 0U;
    uint16_t processed = 0U;
    while (processed < count) {
        struct glyph_point point = points[first + index % count];
        if ((point.flags & 1U) != 0U) {
            if (!add_glyph_edge(outline, transform, current.x, current.y,
                                point.x, point.y)) {
                return false;
            }
            current = point;
            ++index;
            ++processed;
        } else {
            struct glyph_point next = points[first + (index + 1U) % count];
            bool next_on_curve = (next.flags & 1U) != 0U;
            struct glyph_point end = next_on_curve ? next : midpoint(point, next);
            if (!add_glyph_curve(outline, transform, current, point, end)) {
                return false;
            }
            current = end;
            index += next_on_curve ? 2U : 1U;
            processed += next_on_curve ? 2U : 1U;
        }
    }
    return true;
}

static bool flatten_glyph(const struct title_font *font, uint16_t glyph,
                           struct glyph_transform transform,
                           struct glyph_outline *outline, uint32_t depth)
{
    if (glyph >= font->glyph_count || depth > 4U) {
        return false;
    }
    size_t loca = font->loca + (size_t)glyph * (font->short_loca ? 2U : 4U);
    uint32_t start_offset = font->short_loca ? (uint32_t)font_u16(font, loca) * 2U
        : font_u32(font, loca);
    size_t next_loca = loca + (font->short_loca ? 2U : 4U);
    uint32_t end_offset = font->short_loca ? (uint32_t)font_u16(font, next_loca) * 2U
        : font_u32(font, next_loca);
    if (start_offset == end_offset) {
        return true;
    }
    if (start_offset > end_offset || end_offset > font->glyf_length ||
        end_offset - start_offset < 10U) {
        return false;
    }
    size_t offset = font->glyf + start_offset;
    size_t limit = font->glyf + end_offset;
    int16_t contour_count = (int16_t)font_u16(font, offset);
    size_t cursor = offset + 10U;
    if (contour_count < 0) {
        uint16_t flags = 0U;
        do {
            if (cursor + 4U > limit) {
                return false;
            }
            flags = font_u16(font, cursor);
            uint16_t component = font_u16(font, cursor + 2U);
            cursor += 4U;
            bool wide = (flags & 1U) != 0U;
            if ((flags & 2U) == 0U || cursor + (wide ? 4U : 2U) > limit) {
                return false;
            }
            int16_t dx = wide ? (int16_t)font_u16(font, cursor)
                : (int8_t)font->data[cursor];
            int16_t dy = wide ? (int16_t)font_u16(font, cursor + 2U)
                : (int8_t)font->data[cursor + 1U];
            cursor += wide ? 4U : 2U;
            struct glyph_transform local = {.xx = 1.0f, .yy = 1.0f,
                                            .dx = (float)dx, .dy = (float)dy};
            if ((flags & 0x0008U) != 0U) {
                if (cursor + 2U > limit) {
                    return false;
                }
                local.xx = local.yy = (float)(int16_t)font_u16(font, cursor) / 16384.0f;
                cursor += 2U;
            } else if ((flags & 0x0040U) != 0U) {
                if (cursor + 4U > limit) {
                    return false;
                }
                local.xx = (float)(int16_t)font_u16(font, cursor) / 16384.0f;
                local.yy = (float)(int16_t)font_u16(font, cursor + 2U) / 16384.0f;
                cursor += 4U;
            } else if ((flags & 0x0080U) != 0U) {
                if (cursor + 8U > limit) {
                    return false;
                }
                local.xx = (float)(int16_t)font_u16(font, cursor) / 16384.0f;
                local.xy = (float)(int16_t)font_u16(font, cursor + 2U) / 16384.0f;
                local.yx = (float)(int16_t)font_u16(font, cursor + 4U) / 16384.0f;
                local.yy = (float)(int16_t)font_u16(font, cursor + 6U) / 16384.0f;
                cursor += 8U;
            }
            struct glyph_transform combined = {
                .xx = transform.xx * local.xx + transform.xy * local.yx,
                .xy = transform.xx * local.xy + transform.xy * local.yy,
                .yx = transform.yx * local.xx + transform.yy * local.yx,
                .yy = transform.yx * local.xy + transform.yy * local.yy,
                .dx = transform.xx * local.dx + transform.xy * local.dy + transform.dx,
                .dy = transform.yx * local.dx + transform.yy * local.dy + transform.dy,
            };
            if (!flatten_glyph(font, component, combined, outline, depth + 1U)) {
                return false;
            }
        } while ((flags & 0x0020U) != 0U);
        return true;
    }
    if (contour_count == 0) {
        return true;
    }
    if (contour_count > 1024 || cursor + (size_t)contour_count * 2U + 2U > limit) {
        return false;
    }
    uint16_t point_count = font_u16(font, cursor + ((size_t)contour_count - 1U) * 2U) + 1U;
    if (point_count == 0U || point_count > 8192U) {
        return false;
    }
    size_t endpoints = cursor;
    cursor += (size_t)contour_count * 2U;
    uint16_t instructions = font_u16(font, cursor);
    cursor += 2U + instructions;
    if (cursor >= limit) {
        return false;
    }
    struct glyph_point *points = calloc(point_count, sizeof(*points));
    if (points == NULL) {
        return false;
    }
    bool valid = true;
    for (uint16_t i = 0U; i < point_count && valid; ++i) {
        if (cursor >= limit) {
            valid = false;
            break;
        }
        uint8_t flags = font->data[cursor++];
        points[i].flags = flags;
        if ((flags & 8U) != 0U) {
            if (cursor >= limit || i + font->data[cursor] >= point_count) {
                valid = false;
                break;
            }
            uint8_t repeat = font->data[cursor++];
            for (uint8_t j = 0U; j < repeat; ++j) {
                points[++i].flags = flags;
            }
        }
    }
    int32_t position = 0;
    for (uint16_t i = 0U; i < point_count && valid; ++i) {
        uint8_t flags = points[i].flags;
        if ((flags & 2U) != 0U) {
            if (cursor >= limit) {
                valid = false;
                break;
            }
            int32_t delta = font->data[cursor++];
            position += (flags & 16U) != 0U ? delta : -delta;
        } else if ((flags & 16U) == 0U) {
            if (cursor + 2U > limit) {
                valid = false;
                break;
            }
            position += (int16_t)font_u16(font, cursor);
            cursor += 2U;
        }
        points[i].x = (float)position;
    }
    position = 0;
    for (uint16_t i = 0U; i < point_count && valid; ++i) {
        uint8_t flags = points[i].flags;
        if ((flags & 4U) != 0U) {
            if (cursor >= limit) {
                valid = false;
                break;
            }
            int32_t delta = font->data[cursor++];
            position += (flags & 32U) != 0U ? delta : -delta;
        } else if ((flags & 32U) == 0U) {
            if (cursor + 2U > limit) {
                valid = false;
                break;
            }
            position += (int16_t)font_u16(font, cursor);
            cursor += 2U;
        }
        points[i].y = (float)position;
    }
    uint16_t first = 0U;
    for (int32_t i = 0; i < contour_count && valid; ++i) {
        uint16_t end = font_u16(font, endpoints + (size_t)i * 2U);
        if (end < first || end >= point_count) {
            valid = false;
            break;
        }
        valid = flatten_contour(outline, transform, points, first, end - first + 1U);
        first = end + 1U;
    }
    free(points);
    return valid && first == point_count;
}

static uint32_t next_codepoint(const char **cursor)
{
    const unsigned char *bytes = (const unsigned char *)*cursor;
    uint32_t codepoint = *bytes++;
    if (codepoint < 0x80U) {
        *cursor = (const char *)bytes;
        return codepoint;
    }
    uint32_t remaining = codepoint >= 0xf0U && codepoint <= 0xf4U ? 3U :
        codepoint >= 0xe0U && codepoint <= 0xefU ? 2U :
        codepoint >= 0xc2U && codepoint <= 0xdfU ? 1U : 0U;
    if (remaining == 0U) {
        *cursor = (const char *)bytes;
        return '?';
    }
    codepoint &= (1U << (6U - remaining)) - 1U;
    for (uint32_t i = 0U; i < remaining; ++i) {
        if ((bytes[i] & 0xc0U) != 0x80U) {
            *cursor = (const char *)bytes;
            return '?';
        }
        codepoint = codepoint << 6U | (bytes[i] & 0x3fU);
    }
    bytes += remaining;
    *cursor = (const char *)bytes;
    return codepoint;
}

static bool raster_glyph(const struct title_font *font, uint16_t glyph,
                         uint8_t *mask, uint32_t width, uint32_t height,
                         float origin_x, float baseline, float pixels_per_unit)
{
    struct glyph_outline outline = {0};
    bool valid = flatten_glyph(font, glyph,
        (struct glyph_transform){.xx = 1.0f, .yy = 1.0f}, &outline, 0U);
    if (!valid) {
        free(outline.edges);
        return false;
    }
    if (outline.count == 0U) {
        free(outline.edges);
        return true;
    }
    float min_x = (float)width;
    float min_y = (float)height;
    float max_x = 0.0f;
    float max_y = 0.0f;
    for (size_t i = 0U; i < outline.count; ++i) {
        struct glyph_edge *edge = &outline.edges[i];
        edge->x1 = origin_x + edge->x1 * pixels_per_unit;
        edge->x2 = origin_x + edge->x2 * pixels_per_unit;
        edge->y1 = baseline - edge->y1 * pixels_per_unit;
        edge->y2 = baseline - edge->y2 * pixels_per_unit;
        min_x = fminf(min_x, fminf(edge->x1, edge->x2));
        min_y = fminf(min_y, fminf(edge->y1, edge->y2));
        max_x = fmaxf(max_x, fmaxf(edge->x1, edge->x2));
        max_y = fmaxf(max_y, fmaxf(edge->y1, edge->y2));
    }
    int32_t left = (int32_t)floorf(min_x) - 1;
    int32_t top = (int32_t)floorf(min_y) - 1;
    int32_t right = (int32_t)ceilf(max_x) + 1;
    int32_t bottom = (int32_t)ceilf(max_y) + 1;
    if (left < 0) {
        left = 0;
    }
    if (top < 0) {
        top = 0;
    }
    if (right > (int32_t)width) {
        right = (int32_t)width;
    }
    if (bottom > (int32_t)height) {
        bottom = (int32_t)height;
    }
    for (int32_t row = top; row < bottom; ++row) {
        for (int32_t column = left; column < right; ++column) {
            uint32_t inside = 0U;
            for (uint32_t sample_y = 0U; sample_y < 4U; ++sample_y) {
                float y = (float)row + ((float)sample_y + 0.5f) * 0.25f;
                for (uint32_t sample_x = 0U; sample_x < 4U; ++sample_x) {
                    float x = (float)column + ((float)sample_x + 0.5f) * 0.25f;
                    int32_t winding = 0;
                    for (size_t i = 0U; i < outline.count; ++i) {
                        const struct glyph_edge *edge = &outline.edges[i];
                        if ((edge->y1 <= y && edge->y2 > y) ||
                            (edge->y2 <= y && edge->y1 > y)) {
                            float crossing = edge->x1 +
                                (y - edge->y1) * (edge->x2 - edge->x1) /
                                (edge->y2 - edge->y1);
                            if (x < crossing) {
                                winding += edge->y2 > edge->y1 ? 1 : -1;
                            }
                        }
                    }
                    if (winding != 0) {
                        ++inside;
                    }
                }
            }
            uint8_t coverage = (uint8_t)((inside * 255U + 8U) / 16U);
            size_t position = (size_t)row * width + (uint32_t)column;
            if (coverage > mask[position]) {
                mask[position] = coverage;
            }
        }
    }
    free(outline.edges);
    return true;
}

static sulfur_status draw_title_text(struct decoration_canvas *canvas,
                                     const sulfur_window *window)
{
    struct sulfur_wayland_window *native = window->native;
    struct sulfur_wayland_context *context = window->context->native;
    if (context->font.data == NULL && !font_load(&context->font)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint32_t height = DECORATION_TITLE * canvas->scale;
    if (native->title_mask == NULL || native->title_mask_width != canvas->width ||
        native->title_mask_height != height ||
        strcmp(native->title_mask_text, window->requested.title) != 0) {
        if ((size_t)canvas->width > SIZE_MAX / height) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        uint8_t *mask = calloc((size_t)canvas->width * height, 1U);
        if (mask == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        const struct title_font *font = &context->font;
        float font_scale = 13.5f * (float)canvas->scale / font->units_per_em;
        float baseline = (float)height * 0.5f +
            (font->ascent + font->descent) * font_scale * 0.5f;
        float right = ((float)native->outer_width -
                       (window->confirmed.maximized ? 0.0f : DECORATION_BORDER) -
                       3.0f * DECORATION_BUTTON - 16.0f) * canvas->scale;
        float x = 16.0f * canvas->scale;
        uint16_t glyphs[128] = {0};
        uint32_t count = 0U;
        float total = 0.0f;
        const char *cursor = window->requested.title;
        while (*cursor != '\0' && count < 128U) {
            uint32_t codepoint = next_codepoint(&cursor);
            uint16_t glyph = font_glyph(font, codepoint);
            glyphs[count++] = glyph != 0U ? glyph : font_glyph(font, '?');
            total += font_advance(font, glyphs[count - 1U]) * font_scale;
        }
        uint16_t ellipsis = font_glyph(font, 0x2026U);
        float ellipsis_width = font_advance(font, ellipsis) * font_scale;
        bool truncated = total > right - x;
        if (truncated) {
            while (count != 0U && total + ellipsis_width > right - x) {
                total -= font_advance(font, glyphs[--count]) * font_scale;
            }
        }
        for (uint32_t i = 0U; i < count; ++i) {
            if (!raster_glyph(font, glyphs[i], mask, canvas->width, height,
                              x, baseline, font_scale)) {
                free(mask);
                return SULFUR_STATUS_INITIALIZATION_FAILED;
            }
            x += font_advance(font, glyphs[i]) * font_scale;
        }
        if (truncated && ellipsis != 0U && x + ellipsis_width <= right) {
            if (!raster_glyph(font, ellipsis, mask, canvas->width, height,
                              x, baseline, font_scale)) {
                free(mask);
                return SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        }
        free(native->title_mask);
        native->title_mask = mask;
        native->title_mask_width = canvas->width;
        native->title_mask_height = height;
        (void)snprintf(native->title_mask_text, sizeof(native->title_mask_text), "%s",
                       window->requested.title);
    }
    uint32_t color = native->focused ? 0x00f0f2f4U : 0x00b9bec5U;
    for (uint32_t row = 0U; row < height; ++row) {
        for (uint32_t column = 0U; column < canvas->width; ++column) {
            uint8_t alpha = native->title_mask[(size_t)row * canvas->width + column];
            if (alpha != 0U) {
                blend_pixel(canvas, column, row, color, (float)alpha / 255.0f);
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void draw_button(struct decoration_canvas *canvas, const sulfur_window *window,
                        enum decoration_target target, float x, uint32_t text_color)
{
    const struct sulfur_wayland_window *native = window->native;
    bool hovered = native->hovered_target == target;
    bool pressed = native->pressed && native->pressed_target == target && hovered;
    uint32_t background = native->focused ? 0x0031363eU : 0x003a3e44U;
    if (hovered) {
        background = target == DECORATION_TARGET_CLOSE
            ? (pressed ? 0x008c343cU : 0x00a84750U)
            : (pressed ? 0x005d646eU : 0x00484e57U);
        fill_rounded_rect(canvas, x + 2.0f, 4.0f, 32.0f, 32.0f, 6.0f, background);
    }
    float center_x = x + 18.0f;
    if (target == DECORATION_TARGET_MINIMIZE) {
        stroke_line(canvas, center_x - 5.0f, 21.0f,
                    center_x + 5.0f, 21.0f, 1.4f, text_color);
    } else if (target == DECORATION_TARGET_MAXIMIZE) {
        if (window->confirmed.maximized) {
            stroke_rect(canvas, center_x - 3.0f, 14.5f, 9.0f, 8.0f,
                        1.35f, text_color);
            fill_rect(canvas, center_x - 6.0f, 17.0f, 9.0f, 8.0f, background);
            stroke_rect(canvas, center_x - 6.0f, 17.0f, 9.0f, 8.0f,
                        1.35f, text_color);
        } else {
            stroke_rect(canvas, center_x - 5.0f, 15.0f, 10.0f, 9.0f,
                        1.35f, text_color);
        }
    } else if (target == DECORATION_TARGET_CLOSE) {
        stroke_line(canvas, center_x - 4.5f, 15.5f,
                    center_x + 4.5f, 24.5f, 1.5f, text_color);
        stroke_line(canvas, center_x + 4.5f, 15.5f,
                    center_x - 4.5f, 24.5f, 1.5f, text_color);
    }
}

static sulfur_status redraw_decoration(sulfur_window *window)
{
    struct sulfur_wayland_window *native = window->native;
    if (!native->client_decoration) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t scale = (uint32_t)window->confirmed.display_scale;
    uint64_t width = (uint64_t)native->outer_width * scale;
    uint64_t height = (uint64_t)native->outer_height * scale;
    if (width > UINT32_MAX || height > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct sulfur_wayland_context *context = window->context->native;
    struct decoration_image image = {0};
    sulfur_status status = create_image(context, (uint32_t)width, (uint32_t)height, &image);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct decoration_canvas canvas = {
        .pixels = image.pixels,
        .width = (uint32_t)width,
        .height = (uint32_t)height,
        .scale = scale,
    };
    uint32_t base = native->focused ? 0x002d323aU : 0x00363a40U;
    uint32_t title = native->focused ? 0x0031363eU : 0x003a3e44U;
    uint32_t foreground = native->focused ? 0x00f0f2f4U : 0x00b9bec5U;
    fill_canvas(&canvas, base);
    fill_rect(&canvas, 0.0f, 0.0f, (float)native->outer_width,
              (float)DECORATION_TITLE, title);
    fill_rect(&canvas, 0.0f, (float)DECORATION_TITLE - 1.0f,
              (float)native->outer_width, 1.0f, 0x00454b54U);
    uint32_t border = decoration_border(window, window->confirmed.maximized);
    float right = (float)native->outer_width - (float)border;
    if (right >= 3.0f * DECORATION_BUTTON) {
        if (native->can_minimize) {
            draw_button(&canvas, window, DECORATION_TARGET_MINIMIZE,
                        right - 3.0f * DECORATION_BUTTON, foreground);
        }
        if (native->can_maximize && window->requested.resizable) {
            draw_button(&canvas, window, DECORATION_TARGET_MAXIMIZE,
                        right - 2.0f * DECORATION_BUTTON, foreground);
        }
        draw_button(&canvas, window, DECORATION_TARGET_CLOSE,
                    right - DECORATION_BUTTON, foreground);
    }
    status = draw_title_text(&canvas, window);
    munmap(image.pixels, image.length);
    if (status != SULFUR_STATUS_SUCCESS) {
        wl_buffer_destroy(image.buffer);
        return status;
    }
    if (native->decoration_buffer != NULL) {
        wl_buffer_destroy(native->decoration_buffer);
    }
    native->decoration_buffer = image.buffer;
    wl_surface_attach(native->surface, image.buffer, 0, 0);
    if (wl_surface_get_version(native->surface) >= 3U) {
        wl_surface_set_buffer_scale(native->surface, (int32_t)scale);
    }
    wl_surface_damage(native->surface, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(native->surface);
    return flush_window(window);
}

static sulfur_status create_image(struct sulfur_wayland_context *context,
                                  uint32_t width, uint32_t height,
                                  struct decoration_image *image)
{
    if (context->shm == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (width == 0U || height == 0U || width > INT32_MAX / 4U ||
        (uint64_t)width * height * 4U > INT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    image->length = (size_t)width * height * 4U;
    char path[] = "/tmp/sulfur-window-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    unlink(path);
    if (ftruncate(fd, (off_t)image->length) < 0) {
        close(fd);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    image->pixels = mmap(NULL, image->length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (image->pixels == MAP_FAILED) {
        image->pixels = NULL;
        close(fd);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(context->shm, fd, (int32_t)image->length);
    if (pool != NULL) {
        image->buffer = wl_shm_pool_create_buffer(pool, 0, (int32_t)width,
                                                  (int32_t)height, (int32_t)(width * 4U),
                                                  WL_SHM_FORMAT_XRGB8888);
        wl_shm_pool_destroy(pool);
    }
    close(fd);
    if (image->buffer == NULL) {
        munmap(image->pixels, image->length);
        image->pixels = NULL;
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_wayland_present_solid(sulfur_window *window,
                                                   uint32_t red, uint32_t green,
                                                   uint32_t blue)
{
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct sulfur_wayland_context *context = window->context->native;
    struct sulfur_wayland_window *native = window->native;
    uint32_t width = window->confirmed.framebuffer_width;
    uint32_t height = window->confirmed.framebuffer_height;
    struct decoration_image image = {0};
    sulfur_status status = create_image(context, width, height, &image);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t color = ((red & 255U) << 16U) | ((green & 255U) << 8U) | (blue & 255U);
    for (size_t i = 0U; i < (size_t)width * height; ++i) {
        image.pixels[i] = color;
    }
    munmap(image.pixels, image.length);
    if (native->buffer != NULL) {
        wl_buffer_destroy(native->buffer);
    }
    native->buffer = image.buffer;
    native->red = red;
    native->green = green;
    native->blue = blue;
    struct wl_surface *surface = native->client_decoration
        ? native->content_surface : native->surface;
    wl_surface_attach(surface, image.buffer, 0, 0);
    if (wl_surface_get_version(surface) >= 3U) {
        wl_surface_set_buffer_scale(surface, (int32_t)window->confirmed.display_scale);
    }
    wl_surface_damage(surface, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(surface);
    if (native->client_decoration) {
        if (native->decoration_buffer == NULL) {
            status = redraw_decoration(window);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        } else {
            wl_surface_commit(native->surface);
        }
    }
    status = flush_window(window);
    if (status == SULFUR_STATUS_SUCCESS) {
        window->confirmed.visible = true;
    }
    return status;
}
