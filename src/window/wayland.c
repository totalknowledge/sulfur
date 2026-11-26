#define _POSIX_C_SOURCE 200809L

#include "window/window_internal.h"
#include "window/xdg-shell-client-protocol.h"

#include <wayland-client.h>

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

struct sulfur_wayland_context {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct xdg_wm_base *wm_base;
    struct wl_shm *shm;
};

struct sulfur_wayland_window {
    struct wl_surface *surface;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    struct wl_buffer *buffer;
    bool configured;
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
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_window_wayland_context_destroy(sulfur_window_context *context)
{
    if (context == NULL || context->native == NULL) {
        return;
    }
    struct sulfur_wayland_context *native = context->native;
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

static void xdg_surface_configure_event(void *data, struct xdg_surface *xdg_surface,
                                        uint32_t serial)
{
    sulfur_window *window = data;
    struct sulfur_wayland_window *native = window->native;
    xdg_surface_ack_configure(xdg_surface, serial);
    uint32_t previous_width = window->confirmed.logical_width;
    uint32_t previous_height = window->confirmed.logical_height;
    sulfur_window_configure(window, native->pending_width, native->pending_height,
                            native->pending_fullscreen, native->pending_maximized);
    native->configured = true;
    if (native->buffer != NULL &&
        (previous_width != window->confirmed.logical_width ||
         previous_height != window->confirmed.logical_height)) {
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
    window->confirmed.close_requested = true;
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
    (void)data;
    (void)toplevel;
    (void)capabilities;
}

static const struct xdg_toplevel_listener toplevel_listener = {
    .configure = toplevel_configure,
    .close = toplevel_close,
    .configure_bounds = toplevel_configure_bounds,
    .wm_capabilities = toplevel_wm_capabilities,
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
    xdg_toplevel_set_title(native->toplevel, config->title);
    xdg_toplevel_set_min_size(native->toplevel,
                              config->resizable ? (int32_t)config->min_width : (int32_t)config->width,
                              config->resizable ? (int32_t)config->min_height : (int32_t)config->height);
    xdg_toplevel_set_max_size(native->toplevel,
                              config->resizable ? (int32_t)config->max_width : (int32_t)config->width,
                              config->resizable ? (int32_t)config->max_height : (int32_t)config->height);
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
    if (native->buffer != NULL) {
        wl_buffer_destroy(native->buffer);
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
    return flush_window(window);
}

sulfur_status sulfur_window_wayland_set_resizable(sulfur_window *window)
{
    struct sulfur_wayland_window *native = window->native;
    sulfur_window_info *requested = &window->requested;
    xdg_toplevel_set_min_size(native->toplevel,
                              requested->resizable ? (int32_t)requested->min_width
                                                   : (int32_t)window->confirmed.logical_width,
                              requested->resizable ? (int32_t)requested->min_height
                                                   : (int32_t)window->confirmed.logical_height);
    xdg_toplevel_set_max_size(native->toplevel,
                              requested->resizable ? (int32_t)requested->max_width
                                                   : (int32_t)window->confirmed.logical_width,
                              requested->resizable ? (int32_t)requested->max_height
                                                   : (int32_t)window->confirmed.logical_height);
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

sulfur_status sulfur_window_wayland_present_solid(sulfur_window *window,
                                                   uint32_t red, uint32_t green,
                                                   uint32_t blue)
{
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct sulfur_wayland_context *context = window->context->native;
    struct sulfur_wayland_window *native = window->native;
    if (context->shm == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint32_t width = window->confirmed.framebuffer_width;
    uint32_t height = window->confirmed.framebuffer_height;
    if (width == 0U || height == 0U || width > INT32_MAX / 4U ||
        (uint64_t)width * height * 4U > INT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t length = (size_t)width * height * 4U;
    char path[] = "/tmp/sulfur-window-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    unlink(path);
    if (ftruncate(fd, (off_t)length) < 0) {
        close(fd);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    uint32_t *pixels = mmap(NULL, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (pixels == MAP_FAILED) {
        close(fd);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    uint32_t color = ((red & 255U) << 16U) | ((green & 255U) << 8U) | (blue & 255U);
    for (size_t i = 0U; i < (size_t)width * height; ++i) {
        pixels[i] = color;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(context->shm, fd, (int32_t)length);
    struct wl_buffer *buffer = pool != NULL
        ? wl_shm_pool_create_buffer(pool, 0, (int32_t)width, (int32_t)height,
                                    (int32_t)(width * 4U), WL_SHM_FORMAT_XRGB8888)
        : NULL;
    if (pool != NULL) {
        wl_shm_pool_destroy(pool);
    }
    munmap(pixels, length);
    close(fd);
    if (buffer == NULL) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (native->buffer != NULL) {
        wl_buffer_destroy(native->buffer);
    }
    native->buffer = buffer;
    native->red = red;
    native->green = green;
    native->blue = blue;
    wl_surface_attach(native->surface, buffer, 0, 0);
    if (wl_surface_get_version(native->surface) >= 3) {
        wl_surface_set_buffer_scale(native->surface, (int32_t)window->confirmed.display_scale);
    }
    wl_surface_damage(native->surface, 0, 0, INT32_MAX, INT32_MAX);
    wl_surface_commit(native->surface);
    sulfur_status status = flush_window(window);
    if (status == SULFUR_STATUS_SUCCESS) {
        window->confirmed.visible = true;
    }
    return status;
}
