#define _GNU_SOURCE
#define VK_USE_PLATFORM_WAYLAND_KHR

#include <sulfur/format/image.h>
#include <sulfur/graphics.h>
#include <sulfur/input.h>
#include "graphics/graphics_internal.h"
#include "window/window_internal.h"
#include "window/wayland_clipboard.h"
#include "window/cursor-shape-client-protocol.h"
#include "window/xdg-decoration-client-protocol.h"
#include "window/xdg-shell-client-protocol.h"
#include "window/xdg-toplevel-icon-client-protocol.h"

#include <libdecor.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-names.h>
#include <xkbcommon/xkbcommon-compose.h>

#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

enum {
    DECORATION_BORDER = 5,
    DECORATION_TITLE = 40,
    DECORATION_BUTTON = 36,
    PRESENTATION_DRAIN_MS = 250,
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
static const struct wl_touch_listener touch_listener;
static sulfur_status redraw_decoration(sulfur_window *window);
static sulfur_status publish_window_event(sulfur_window *window, sulfur_window_event_kind kind);

struct wayland_contact {
    sulfur_window *window;
    int32_t id;
    double x;
    double y;
};

struct wayland_libdecor {
    void *library;
    struct libdecor *context;
    int fd;
    sulfur_event_source source;
    sulfur_status initialization_status;
    bool failed;
    typeof(&libdecor_new) new;
    typeof(&libdecor_unref) unref;
    typeof(&libdecor_get_fd) get_fd;
    typeof(&libdecor_dispatch) dispatch;
    typeof(&libdecor_decorate) decorate;
    typeof(&libdecor_frame_unref) frame_unref;
    typeof(&libdecor_frame_map) frame_map;
    typeof(&libdecor_frame_set_title) frame_set_title;
    typeof(&libdecor_frame_set_app_id) frame_set_app_id;
    typeof(&libdecor_frame_get_xdg_toplevel) frame_get_xdg_toplevel;
    typeof(&libdecor_frame_set_min_content_size) frame_set_min_content_size;
    typeof(&libdecor_frame_set_max_content_size) frame_set_max_content_size;
    typeof(&libdecor_frame_set_capabilities) frame_set_capabilities;
    typeof(&libdecor_frame_unset_capabilities) frame_unset_capabilities;
    typeof(&libdecor_frame_set_fullscreen) frame_set_fullscreen;
    typeof(&libdecor_frame_unset_fullscreen) frame_unset_fullscreen;
    typeof(&libdecor_frame_set_maximized) frame_set_maximized;
    typeof(&libdecor_frame_unset_maximized) frame_unset_maximized;
    typeof(&libdecor_frame_set_minimized) frame_set_minimized;
    typeof(&libdecor_frame_translate_coordinate) frame_translate_coordinate;
    typeof(&libdecor_frame_is_visible) frame_is_visible;
    typeof(&libdecor_frame_set_visibility) frame_set_visibility;
    typeof(&libdecor_configuration_get_content_size) configuration_get_content_size;
    typeof(&libdecor_configuration_get_window_state) configuration_get_window_state;
    typeof(&libdecor_state_new) state_new;
    typeof(&libdecor_state_free) state_free;
    typeof(&libdecor_frame_commit) frame_commit;
};

struct wayland_output {
    struct wl_list link;
    struct wl_output *output;
    uint32_t global;
    sulfur_window_display_information pending;
    sulfur_window_display_information info;
};

struct sulfur_wayland_context {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_list outputs;
    uint64_t next_display_id;
    sulfur_status output_status;
    struct xdg_wm_base *wm_base;
    struct xdg_toplevel_icon_manager_v1 *icon_manager;
    struct wl_shm *shm;
    struct wl_subcompositor *subcompositor;
    sulfur_graphics_context *graphics;
    struct wl_seat *seat;
    struct wl_data_device_manager *data_device_manager;
    sulfur_wayland_clipboard *clipboard;
    struct wl_pointer *pointer;
    struct wl_keyboard *keyboard;
    struct wl_touch *touch;
    struct wp_cursor_shape_manager_v1 *cursor_manager;
    struct wp_cursor_shape_device_v1 *cursor_device;
    sulfur_window_context *owner;
    sulfur_window *pointer_window;
    sulfur_window *pointer_content_window;
    sulfur_window *keyboard_window;
    sulfur_input_device_id pointer_id;
    sulfur_input_device_id keyboard_id;
    sulfur_input_device_id touch_id;
    double content_x;
    double content_y;
    double scroll[2];
    int32_t scroll_steps[2];
    uint32_t scroll_time;
    struct xkb_state *key_state;
    uint32_t modifiers;
    uint32_t repeat_key;
    bool repeat_held;
    int32_t repeat_rate;
    int32_t repeat_delay;
    sulfur_event_timer repeat_timer;
    struct wayland_contact *contacts;
    size_t contact_count;
    uint32_t pointer_serial;
    int32_t pointer_x;
    int32_t pointer_y;
    struct zxdg_decoration_manager_v1 *decoration_manager;
    bool read_prepared;
    struct wayland_libdecor libdecor;

    struct xkb_compose_table *compose_table;
    struct xkb_compose_state *compose_state;
};

struct sulfur_wayland_window {
    struct wl_surface *surface;
    struct libdecor_frame *libdecor_frame;
    enum libdecor_window_state libdecor_window_state;
    uint32_t floating_width;
    uint32_t floating_height;
    uint64_t fullscreen_display;
    bool floating;
    bool size_pending;
    bool application_size;
    struct xdg_surface *xdg_surface;
    struct xdg_toplevel *toplevel;
    struct wl_surface *content_surface;
    struct wl_subsurface *content_subsurface;
    struct zxdg_toplevel_decoration_v1 *decoration;
    VkSurfaceKHR vulkan_surface;
    VkSurfaceKHR vulkan_content_surface;
    sulfur_graphics_target *graphics_target;
    sulfur_graphics_texture *title_icon;
    sulfur_graphics_target *graphics_content_target;
    bool content_rendered;
    bool custom_content;
    bool decoration_rendered;
    bool configured;
    bool libdecor_commit_requested, applying_libdecor_visibility, libdecor_waiting_for_content;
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
    uint32_t pending_width;
    uint32_t pending_height;
    bool pending_fullscreen;
    bool pending_maximized;
    bool pending_suspended;
    bool pending_constrained;
    bool pending_resizing;
    uint32_t red;
    uint32_t green;
    uint32_t blue;
    sulfur_status presentation_status;
    struct timespec last_presented;
};

static int64_t elapsed_milliseconds(const struct timespec *start)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) {
        return INT64_MAX;
    }
    return (int64_t)(now.tv_sec - start->tv_sec) * 1000 + (now.tv_nsec - start->tv_nsec) / 1000000;
}

static void presentation_frame_done(void *data, struct wl_callback *callback, uint32_t time)
{
    (void)callback;
    (void)time;
    --*(unsigned *)data;
}

static const struct wl_callback_listener presentation_frame_listener = {
    .done = presentation_frame_done,
};

/* Mutter 50 crashes when a surface is destroyed while one of its commits still waits for a
 * presentation barrier. Wait for the frame that follows the last commits. A hidden window may
 * never get one, so the wait is bounded, and older commits need none. */
static void drain_presentations(struct sulfur_wayland_context *context, const struct sulfur_wayland_window *native)
{
    if (!native->content_rendered || (native->content_surface != NULL && !native->decoration_rendered) ||
        elapsed_milliseconds(&native->last_presented) >= PRESENTATION_DRAIN_MS) {
        return;
    }
    struct wl_event_queue *queue = wl_display_create_queue(context->display);
    if (queue == NULL) {
        return;
    }
    if (context->read_prepared) {
        /* Reading here would wait for this thread's own prepared read. */
        wl_display_cancel_read(context->display);
        context->read_prepared = false;
    }
    /* A synchronized content surface applies its state with the parent, so the parent commits last. */
    struct wl_surface *const surfaces[] = {native->content_surface, native->surface};
    struct wl_callback *callbacks[2] = {NULL, NULL};
    unsigned pending = 0U;
    for (size_t i = 0U; i < 2U; ++i) {
        struct wl_surface *wrapper = surfaces[i] != NULL ? wl_proxy_create_wrapper(surfaces[i]) : NULL;
        if (wrapper == NULL) {
            continue;
        }
        wl_proxy_set_queue((struct wl_proxy *)wrapper, queue);
        callbacks[i] = wl_surface_frame(wrapper);
        wl_proxy_wrapper_destroy(wrapper);
        if (callbacks[i] != NULL) {
            (void)wl_callback_add_listener(callbacks[i], &presentation_frame_listener, &pending);
            ++pending;
        }
        wl_surface_commit(surfaces[i]);
    }
    struct timespec start;
    bool waiting = clock_gettime(CLOCK_MONOTONIC, &start) == 0;
    while (waiting && pending != 0U) {
        if (wl_display_prepare_read_queue(context->display, queue) != 0) {
            waiting = wl_display_dispatch_queue_pending(context->display, queue) >= 0;
            continue;
        }
        (void)wl_display_flush(context->display);
        const int64_t remaining = PRESENTATION_DRAIN_MS - elapsed_milliseconds(&start);
        struct pollfd descriptor = {.fd = wl_display_get_fd(context->display), .events = POLLIN};
        const int ready = remaining > 0 ? poll(&descriptor, 1U, (int)remaining) : 0;
        if (ready <= 0) {
            wl_display_cancel_read(context->display);
            waiting = ready < 0 && errno == EINTR;
        } else {
            waiting = wl_display_read_events(context->display) == 0 &&
                wl_display_dispatch_queue_pending(context->display, queue) >= 0;
        }
    }
    for (size_t i = 0U; i < 2U; ++i) {
        if (callbacks[i] != NULL) {
            wl_callback_destroy(callbacks[i]);
        }
    }
    wl_event_queue_destroy(queue);
}

static sulfur_status create_graphics_surface(struct sulfur_wayland_context *context,
                                             struct wl_surface *surface,
                                             VkSurfaceKHR *vulkan_surface,
                                             sulfur_graphics_target **target)
{
    sulfur_graphics_native graphics_native;
    sulfur_status status = sulfur_graphics_get_native(context->graphics, &graphics_native);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const VkWaylandSurfaceCreateInfoKHR surface_info = {
        .sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR,
        .display = context->display,
        .surface = surface,
    };
    if (vkCreateWaylandSurfaceKHR(graphics_native.instance, &surface_info, NULL,
                                 vulkan_surface) != VK_SUCCESS) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    status = sulfur_graphics_target_create(context->graphics, *vulkan_surface, target);
    if (status != SULFUR_STATUS_SUCCESS) {
        vkDestroySurfaceKHR(graphics_native.instance, *vulkan_surface, NULL);
        *vulkan_surface = VK_NULL_HANDLE;
    }
    return status;
}

static sulfur_status destroy_graphics_surface(struct sulfur_wayland_context *context,
                                     VkSurfaceKHR *vulkan_surface,
                                     sulfur_graphics_target **target)
{
    sulfur_status status = sulfur_graphics_target_destroy_checked(target);
    if (*target != NULL) {
        return status;
    }
    if (*vulkan_surface != VK_NULL_HANDLE) {
        sulfur_graphics_native graphics_native;
        if (sulfur_graphics_get_native(context->graphics, &graphics_native) ==
            SULFUR_STATUS_SUCCESS) {
            vkDestroySurfaceKHR(graphics_native.instance, *vulkan_surface, NULL);
        }
        *vulkan_surface = VK_NULL_HANDLE;
    }
    return status;
}

static void shm_format(void *data, struct wl_shm *shm, uint32_t format)
{
    (void)data;
    (void)shm;
    (void)format;
}

static const struct wl_shm_listener shm_listener = {.format = shm_format};

static void icon_manager_size(void *data, struct xdg_toplevel_icon_manager_v1 *manager, int32_t size)
{
    (void)data;
    (void)manager;
    (void)size;
}

static void icon_manager_done(void *data, struct xdg_toplevel_icon_manager_v1 *manager)
{
    (void)data;
    (void)manager;
}

static const struct xdg_toplevel_icon_manager_v1_listener icon_manager_listener = {
    .icon_size = icon_manager_size, .done = icon_manager_done,
};

static void output_geometry(void *data, struct wl_output *output, int32_t x, int32_t y,
    int32_t physical_width, int32_t physical_height, int32_t subpixel,
    const char *make, const char *model, int32_t transform)
{
    (void)data;
    (void)output;
    (void)x;
    (void)y;
    (void)physical_width;
    (void)physical_height;
    (void)subpixel;
    (void)make;
    (void)model;
    (void)transform;
}

static void output_mode(void *data, struct wl_output *output, uint32_t flags,
    int32_t width, int32_t height, int32_t refresh)
{
    struct wayland_output *display = data;
    if ((flags & WL_OUTPUT_MODE_CURRENT) != 0U) {
        display->pending.mode_width = width > 0 ? (uint32_t)width : 0U;
        display->pending.mode_height = height > 0 ? (uint32_t)height : 0U;
        display->pending.refresh_millihz = refresh > 0 ? (uint32_t)refresh : 0U;
        if (wl_output_get_version(output) < WL_OUTPUT_DONE_SINCE_VERSION) {
            display->info = display->pending;
        }
    }
}

static void output_done(void *data, struct wl_output *output)
{
    (void)output;
    struct wayland_output *display = data;
    display->info = display->pending;
}

static void output_scale(void *data, struct wl_output *output, int32_t scale)
{
    (void)output;
    struct wayland_output *display = data;
    display->pending.scale = scale > 0 ? (uint32_t)scale : 1U;
}

static void output_name(void *data, struct wl_output *output, const char *name)
{
    (void)output;
    struct wayland_output *display = data;
    (void)snprintf(display->pending.name, sizeof(display->pending.name), "%s", name);
}

static void output_description(void *data, struct wl_output *output, const char *description)
{
    (void)output;
    struct wayland_output *display = data;
    (void)snprintf(display->pending.description, sizeof(display->pending.description), "%s", description);
}

static const struct wl_output_listener output_listener = {
    .geometry = output_geometry,
    .mode = output_mode,
    .done = output_done,
    .scale = output_scale,
    .name = output_name,
    .description = output_description,
};

static void remove_output(struct wayland_output *display)
{
    wl_list_remove(&display->link);
    if (wl_output_get_version(display->output) >= WL_OUTPUT_RELEASE_SINCE_VERSION) {
        wl_output_release(display->output);
    } else {
        wl_output_destroy(display->output);
    }
    free(display);
}

static void add_output(struct sulfur_wayland_context *context, uint32_t name, uint32_t version)
{
    struct wayland_output *display = calloc(1U, sizeof(*display));
    if (display == NULL) {
        context->output_status = SULFUR_STATUS_ALLOCATION_FAILED;
        return;
    }
    display->output = wl_registry_bind(context->registry, name, &wl_output_interface,
        version < 4U ? version : 4U);
    if (display->output == NULL) {
        free(display);
        context->output_status = SULFUR_STATUS_ALLOCATION_FAILED;
        return;
    }
    wl_list_insert(context->outputs.prev, &display->link);
    if (wl_output_add_listener(display->output, &output_listener, display) < 0) {
        remove_output(display);
        context->output_status = SULFUR_STATUS_INITIALIZATION_FAILED;
        return;
    }
    display->global = name;
    display->info = (sulfur_window_display_information){.id = ++context->next_display_id, .scale = 1U};
    display->pending = display->info;
}

static struct wl_output *find_output(const struct sulfur_wayland_context *context, uint64_t id)
{
    const struct wayland_output *display;
    wl_list_for_each(display, &context->outputs, link) {
        if (display->info.id == id) {
            return display->output;
        }
    }
    return NULL;
}

static void registry_global(void *data, struct wl_registry *registry,
                            uint32_t name, const char *interface, uint32_t version)
{
    struct sulfur_wayland_context *native = data;
    if (strcmp(interface, wl_compositor_interface.name) == 0 && native->compositor == NULL) {
        native->compositor = wl_registry_bind(registry, name, &wl_compositor_interface,
                                              version < 6U ? version : 6U);
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        add_output(native, name, version);
    } else if (strcmp(interface, xdg_wm_base_interface.name) == 0 && native->wm_base == NULL) {
        native->wm_base = wl_registry_bind(registry, name, &xdg_wm_base_interface,
                                           version < 6U ? version : 6U);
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
    } else if (strcmp(interface, wl_data_device_manager_interface.name) == 0 &&
               native->data_device_manager == NULL) {
        native->data_device_manager = wl_registry_bind(registry, name,
            &wl_data_device_manager_interface, version < 3U ? version : 3U);
    } else if (strcmp(interface, wp_cursor_shape_manager_v1_interface.name) == 0 &&
               native->cursor_manager == NULL) {
        native->cursor_manager = wl_registry_bind(
            registry, name, &wp_cursor_shape_manager_v1_interface, 1U);
    } else if (strcmp(interface, wl_shm_interface.name) == 0 && native->shm == NULL) {
        native->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1U);
        if (native->shm != NULL && wl_shm_add_listener(native->shm, &shm_listener, NULL) < 0) {
            wl_shm_destroy(native->shm);
            native->shm = NULL;
        }
    } else if (strcmp(interface, xdg_toplevel_icon_manager_v1_interface.name) == 0 && native->icon_manager == NULL) {
        native->icon_manager = wl_registry_bind(registry, name, &xdg_toplevel_icon_manager_v1_interface, 1U);
        if (native->icon_manager != NULL &&
            xdg_toplevel_icon_manager_v1_add_listener(native->icon_manager, &icon_manager_listener, NULL) < 0) {
            xdg_toplevel_icon_manager_v1_destroy(native->icon_manager);
            native->icon_manager = NULL;
        }
    }
}

static void registry_global_remove(void *data, struct wl_registry *registry, uint32_t name)
{
    (void)registry;
    struct sulfur_wayland_context *native = data;
    struct wayland_output *display;
    wl_list_for_each(display, &native->outputs, link) {
        if (display->global == name) {
            remove_output(display);
            return;
        }
    }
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

static void publish_input(struct sulfur_wayland_context *native, sulfur_window *window,
                          sulfur_input_device_id device, sulfur_input_event event)
{
    if (native->owner->input == NULL || device == 0U || window == NULL) {
        return;
    }
    event.window_id = window->confirmed.id;
    event.device_id = device;
    event.modifiers = native->modifiers;
    sulfur_status status = sulfur_input_publish(native->owner->input, &event);
    if (status != SULFUR_STATUS_SUCCESS && native->owner->event_status == SULFUR_STATUS_SUCCESS) {
        native->owner->event_status = status;
    }
}

static sulfur_window *window_for_surface(struct sulfur_wayland_context *native,
                                          struct wl_surface *surface, bool content)
{
    for (size_t i = 0U; i < native->owner->window_count; ++i) {
        sulfur_window *window = native->owner->windows[i];
        const struct sulfur_wayland_window *state = window->native;
        if (state != NULL && !window->confirmed.close_requested && (state->content_surface == surface ||
            (state->surface == surface && (!content || state->content_surface == NULL)))) {
            return window;
        }
    }
    return NULL;
}

static void cancel_repeat(struct sulfur_wayland_context *native)
{
    native->repeat_held = false;
    if (native->repeat_timer != 0U) {
        (void)sulfur_event_loop_cancel_timer(native->owner->event_loop, native->repeat_timer);
        native->repeat_timer = 0U;
    }
}

static void remove_device(struct sulfur_wayland_context *native, sulfur_input_device_id *device)
{
    if (*device != 0U) {
        (void)sulfur_input_device_remove(native->owner->input, *device);
        *device = 0U;
    }
}

static void cancel_contacts(struct sulfur_wayland_context *native, const sulfur_window *window)
{
    for (size_t i = 0U; i < native->contact_count;) {
        struct wayland_contact contact = native->contacts[i];
        if (window != NULL && contact.window != window) {
            ++i;
            continue;
        }
        publish_input(native, contact.window, native->touch_id, (sulfur_input_event){
            .kind = SULFUR_INPUT_CONTACT_CANCELLED, .contact_id = (uint32_t)contact.id,
            .x = contact.x, .y = contact.y,
        });
        native->contacts[i] = native->contacts[--native->contact_count];
    }
}

sulfur_status sulfur_window_wayland_attach_input(sulfur_window_context *context)
{
    struct sulfur_wayland_context *native = context->native;
    if (native == NULL || native->seat == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (native->clipboard != NULL) {
        const sulfur_status status = sulfur_wayland_clipboard_attach(native->clipboard,
            context->input, context->event_loop);
        if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_RESOURCE_BUSY) {
            return status;
        }
    }
    const struct {
        sulfur_input_device_id *id;
        bool present;
        const char *name;
        sulfur_input_classification classification;
        uint32_t first_code;
        size_t count;
        sulfur_input_control_kind kind;
    } devices[] = {
        {&native->pointer_id, native->pointer != NULL, "Wayland pointer",
         SULFUR_INPUT_CLASS_POINTER, BTN_MOUSE, BTN_JOYSTICK - BTN_MOUSE, SULFUR_INPUT_CONTROL_BUTTON},
        {&native->keyboard_id, native->keyboard != NULL, "Wayland keyboard",
         SULFUR_INPUT_CLASS_KEYBOARD, 0, KEY_MAX + 1U, SULFUR_INPUT_CONTROL_KEY},
        {&native->touch_id, native->touch != NULL, "Wayland touch",
         SULFUR_INPUT_CLASS_TOUCH, 0, 0, SULFUR_INPUT_CONTROL_CONTACT},
    };
    sulfur_input_control controls[KEY_MAX + 1U] = {0};
    for (size_t i = 0U; i < sizeof(devices) / sizeof(devices[0]); ++i) {
        if (!devices[i].present || *devices[i].id != 0U) {
            continue;
        }
        size_t axis_count = devices[i].classification == SULFUR_INPUT_CLASS_POINTER ? 2U : 0U;
        if (axis_count > 0U) {
            controls[0] = (sulfur_input_control){.kind = SULFUR_INPUT_CONTROL_RELATIVE_AXIS,
                                                .native_code = REL_WHEEL};
            controls[1] = (sulfur_input_control){.kind = SULFUR_INPUT_CONTROL_RELATIVE_AXIS,
                                                .native_code = REL_HWHEEL};
        }
        for (size_t j = 0U; j < devices[i].count; ++j) {
            controls[axis_count + j] = (sulfur_input_control){
                .kind = devices[i].kind, .native_code = devices[i].first_code + (uint32_t)j,
                .maximum = 1.0,
            };
        }
        const sulfur_input_device_information info = {
            .backend = SULFUR_INPUT_BACKEND_WAYLAND,
            .classification = devices[i].classification,
            .name = devices[i].name, .seat_id = 1U, .logical_source = true,
        };
        sulfur_status status = sulfur_input_device_register(context->input, &info, controls,
            axis_count + devices[i].count, devices[i].id);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_window_wayland_detach_input(sulfur_window_context *context)
{
    struct sulfur_wayland_context *native = context->native;
    if (native->clipboard != NULL) {
        sulfur_wayland_clipboard_detach(native->clipboard);
    }
    cancel_repeat(native);
    cancel_contacts(native, NULL);
    remove_device(native, &native->touch_id);
    remove_device(native, &native->pointer_id);
    remove_device(native, &native->keyboard_id);
}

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
        publish_input(native, native->pointer_content_window, native->pointer_id,
                      (sulfur_input_event){.kind = SULFUR_INPUT_POINTER_LEFT});
        native->pointer_window = NULL;
        native->pointer_content_window = NULL;
        remove_device(native, &native->pointer_id);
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
        cancel_repeat(native);
        publish_input(native, native->keyboard_window, native->keyboard_id,
                      (sulfur_input_event){.kind = SULFUR_INPUT_FOCUS_CHANGED});
        native->keyboard_window = NULL;
        sulfur_wayland_clipboard_set_focus(native->clipboard, false);
        remove_device(native, &native->keyboard_id);
        if (wl_keyboard_get_version(native->keyboard) >= 3U) {
            wl_keyboard_release(native->keyboard);
        } else {
            wl_keyboard_destroy(native->keyboard);
        }
        native->keyboard = NULL;
    }
    if ((capabilities & WL_SEAT_CAPABILITY_TOUCH) != 0U && native->touch == NULL) {
        native->touch = wl_seat_get_touch(seat);
        if (native->touch != NULL && wl_touch_add_listener(native->touch, &touch_listener, native) < 0) {
            wl_touch_destroy(native->touch);
            native->touch = NULL;
        }
    } else if ((capabilities & WL_SEAT_CAPABILITY_TOUCH) == 0U && native->touch != NULL) {
        cancel_contacts(native, NULL);
        remove_device(native, &native->touch_id);
        if (wl_touch_get_version(native->touch) >= 3U) {
            wl_touch_release(native->touch);
        } else {
            wl_touch_destroy(native->touch);
        }
        native->touch = NULL;
    }
    if (native->owner->input != NULL) {
        sulfur_status status = sulfur_window_wayland_attach_input(native->owner);
        if (status != SULFUR_STATUS_SUCCESS) {
            native->owner->event_status = status;
        }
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

static _Thread_local struct sulfur_wayland_context *dispatching_libdecor;

static sulfur_status dispatch_events(sulfur_window_context *context, int timeout);

static sulfur_status report_libdecor_failure(const struct sulfur_wayland_context *native,
    sulfur_status status, const char *operation, const char *detail)
{
    fprintf(stderr, "Sulfur libdecor: %s failed (%s)%s%s\n", operation,
        sulfur_status_string(status), detail != NULL ? ": " : "", detail != NULL ? detail : "");
    const int error = wl_display_get_error(native->display);
    if (error == EPROTO) {
        const struct wl_interface *interface = NULL;
        uint32_t object = 0;
        const uint32_t code = wl_display_get_protocol_error(native->display, &interface, &object);
        fprintf(stderr, "Sulfur Wayland: %s@%u protocol error %u\n",
            interface != NULL ? interface->name : "object", object, code);
    } else if (error != 0) {
        fprintf(stderr, "Sulfur Wayland: %s\n", strerror(error));
    }
    return status;
}

static void libdecor_error(struct libdecor *decor, enum libdecor_error error, const char *message)
{
    (void)decor;
    struct sulfur_wayland_context *native = dispatching_libdecor;
    if (native != NULL) {
        native->libdecor.failed = true;
    }
    fprintf(stderr, "Sulfur libdecor error %d: %s\n", (int)error, message != NULL ? message : "No details");
}

static struct libdecor_interface libdecor_interface = {.error = libdecor_error};

static sulfur_status dispatch_libdecor(struct sulfur_wayland_context *native)
{
    struct wayland_libdecor *decor = &native->libdecor;
    if (decor->context == NULL || decor->failed) {
        return SULFUR_STATUS_SUCCESS;
    }
    struct sulfur_wayland_context *previous = dispatching_libdecor;
    dispatching_libdecor = native;
    int result = decor->dispatch(decor->context, 0);
    dispatching_libdecor = previous;
    if (result < 0 && result != -EINTR && !decor->failed) {
        return report_libdecor_failure(native, SULFUR_STATUS_TRANSFER_FAILED, "libdecor_dispatch", strerror(-result));
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status libdecor_source_ready(void *user, uint32_t readiness)
{
    struct sulfur_wayland_context *native = user;
    if ((readiness & SULFUR_EVENT_ERROR) != 0U) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    if (native->read_prepared) {
        wl_display_cancel_read(native->display);
        native->read_prepared = false;
    }
    return dispatch_libdecor(native);
}

static sulfur_status attach_libdecor_source(struct sulfur_wayland_context *native,
    sulfur_event_loop *loop)
{
    struct wayland_libdecor *decor = &native->libdecor;
    if (loop == NULL || decor->context == NULL || decor->failed || decor->fd == wl_display_get_fd(native->display)) {
        return SULFUR_STATUS_SUCCESS;
    }
    return sulfur_event_loop_add_source(loop, decor->fd, SULFUR_EVENT_READABLE,
        NULL, libdecor_source_ready, NULL, native, &decor->source);
}

static bool initial_event_timed_out(const struct timespec *start)
{
    struct timespec now;
    return clock_gettime(CLOCK_MONOTONIC, &now) != 0 || now.tv_sec - start->tv_sec > 3 ||
        (now.tv_sec - start->tv_sec == 3 && now.tv_nsec >= start->tv_nsec);
}

static sulfur_status initialize_libdecor(struct sulfur_wayland_context *native)
{
    struct wayland_libdecor *decor = &native->libdecor;
    if (decor->library != NULL) {
        sulfur_status status = decor->failed ? SULFUR_STATUS_INITIALIZATION_FAILED : decor->initialization_status;
        return status != SULFUR_STATUS_SUCCESS ? report_libdecor_failure(native, status, "reuse of libdecor context",
            "The context previously failed") : SULFUR_STATUS_SUCCESS;
    }
    decor->library = dlopen("libdecor-0.so.0", RTLD_NOW | RTLD_LOCAL);
    if (decor->library == NULL) {
        return report_libdecor_failure(native, SULFUR_STATUS_UNSUPPORTED,
            "dlopen(libdecor-0.so.0)", dlerror());
    }
    sulfur_status status = SULFUR_STATUS_UNSUPPORTED;
#define LOAD_LIBDECOR(member) do { \
        void *symbol = dlsym(decor->library, "libdecor_" #member); \
        static_assert(sizeof(decor->member) == sizeof(symbol)); \
        if (symbol == NULL) { \
            (void)report_libdecor_failure(native, status, "dlsym(libdecor_" #member ")", dlerror()); \
            goto unavailable; \
        } \
        memcpy(&decor->member, &symbol, sizeof(symbol)); \
    } while (0)
    LOAD_LIBDECOR(new);
    LOAD_LIBDECOR(unref);
    LOAD_LIBDECOR(get_fd);
    LOAD_LIBDECOR(dispatch);
    LOAD_LIBDECOR(decorate);
    LOAD_LIBDECOR(frame_unref);
    LOAD_LIBDECOR(frame_map);
    LOAD_LIBDECOR(frame_set_title);
    LOAD_LIBDECOR(frame_set_app_id);
    LOAD_LIBDECOR(frame_set_min_content_size);
    LOAD_LIBDECOR(frame_set_max_content_size);
    LOAD_LIBDECOR(frame_set_capabilities);
    LOAD_LIBDECOR(frame_unset_capabilities);
    LOAD_LIBDECOR(frame_set_fullscreen);
    LOAD_LIBDECOR(frame_unset_fullscreen);
    LOAD_LIBDECOR(frame_set_maximized);
    LOAD_LIBDECOR(frame_unset_maximized);
    LOAD_LIBDECOR(frame_set_minimized);
    LOAD_LIBDECOR(frame_translate_coordinate);
    LOAD_LIBDECOR(frame_is_visible);
    LOAD_LIBDECOR(frame_set_visibility);
    LOAD_LIBDECOR(configuration_get_content_size);
    LOAD_LIBDECOR(configuration_get_window_state);
    LOAD_LIBDECOR(state_new);
    LOAD_LIBDECOR(state_free);
    LOAD_LIBDECOR(frame_commit);
#undef LOAD_LIBDECOR
    void *toplevel_symbol = dlsym(decor->library, "libdecor_frame_get_xdg_toplevel");
    static_assert(sizeof(decor->frame_get_xdg_toplevel) == sizeof(toplevel_symbol));
    memcpy(&decor->frame_get_xdg_toplevel, &toplevel_symbol, sizeof(toplevel_symbol));
    struct sulfur_wayland_context *previous = dispatching_libdecor;
    dispatching_libdecor = native;
    decor->context = decor->new(native->display, &libdecor_interface);
    dispatching_libdecor = previous;
    if (decor->context == NULL || decor->failed) {
        status = report_libdecor_failure(native, SULFUR_STATUS_INITIALIZATION_FAILED, "libdecor_new", NULL);
        goto cleanup;
    }
    decor->fd = decor->get_fd(decor->context);
    if (decor->fd < 0) {
        status = report_libdecor_failure(native, SULFUR_STATUS_INITIALIZATION_FAILED,
            "libdecor_get_fd", "The library returned an invalid event descriptor");
        goto cleanup;
    }
    status = attach_libdecor_source(native, native->owner->event_loop);
    if (status == SULFUR_STATUS_SUCCESS) {
        return status;
    }
    (void)report_libdecor_failure(native, status, "event source registration", NULL);

cleanup:
    if (decor->context != NULL && !decor->failed) {
        decor->unref(decor->context);
        decor->context = NULL;
    }
    decor->initialization_status = status;
    return status;

unavailable:
    dlclose(decor->library);
    *decor = (struct wayland_libdecor){0};
    return status;
}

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
    wl_list_init(&native->outputs);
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
        xdg_wm_base_add_listener(native->wm_base, &wm_base_listener, native) < 0 ||
        (native->seat != NULL && wl_seat_add_listener(native->seat, &seat_listener, native) < 0) ||
        wl_display_roundtrip(native->display) < 0) {
        sulfur_window_wayland_context_destroy(context);
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_status status = native->output_status;
    if (status == SULFUR_STATUS_SUCCESS && native->seat != NULL && native->data_device_manager != NULL) {
        status = sulfur_wayland_clipboard_create(native->data_device_manager, native->seat, &native->clipboard);
        if (status == SULFUR_STATUS_SUCCESS) {
            native->data_device_manager = NULL;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_context_create(&native->graphics);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_window_wayland_context_destroy(context);
        return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_wayland_context_destroy(sulfur_window_context *context)
{
    if (context == NULL || context->native == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    struct sulfur_wayland_context *native = context->native;
    if (native->graphics != NULL) {
        sulfur_status status = sulfur_graphics_context_destroy(native->graphics);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        native->graphics = NULL;
    }
    if (native->libdecor.context != NULL && !native->libdecor.failed) {
        native->libdecor.unref(native->libdecor.context);
    }
    sulfur_wayland_clipboard_destroy(native->clipboard);
    if (native->data_device_manager != NULL) {
        wl_data_device_manager_destroy(native->data_device_manager);
    }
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
    xkb_state_unref(native->key_state);
    free(native->contacts);
    if (native->touch != NULL) {
        if (wl_touch_get_version(native->touch) >= 3U) {
            wl_touch_release(native->touch);
        } else {
            wl_touch_destroy(native->touch);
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
    if (native->icon_manager != NULL) {
        xdg_toplevel_icon_manager_v1_destroy(native->icon_manager);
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
    struct wayland_output *display, *next;
    wl_list_for_each_safe(display, next, &native->outputs, link) {
        remove_output(display);
    }
    if (native->registry != NULL) {
        wl_registry_destroy(native->registry);
    }
    if (native->display != NULL) {
        wl_display_disconnect(native->display);
    }
    if (native->libdecor.library != NULL) {
        dlclose(native->libdecor.library);
    }
    free(native);
    context->native = NULL;
    return SULFUR_STATUS_SUCCESS;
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
    if (factor > 0 && !window->confirmed.close_requested) {
        double previous_scale = window->confirmed.display_scale;
        window->confirmed.display_scale = factor;
        uint64_t width = (uint64_t)window->confirmed.logical_width * (uint32_t)factor;
        uint64_t height = (uint64_t)window->confirmed.logical_height * (uint32_t)factor;
        window->confirmed.framebuffer_width = width > UINT32_MAX ? UINT32_MAX : (uint32_t)width;
        window->confirmed.framebuffer_height = height > UINT32_MAX ? UINT32_MAX : (uint32_t)height;
        wl_surface_set_buffer_scale(surface, factor);
        struct sulfur_wayland_window *native = window->native;
        if (previous_scale != factor) {
            native->decoration_rendered = false;
            if (native->content_rendered && !native->custom_content && !window->confirmed.minimized) {
                native->presentation_status = sulfur_window_wayland_present_solid(
                    window, native->red, native->green, native->blue);
            }
            publish_window_event(window, SULFUR_WINDOW_CONFIGURED);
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

static sulfur_status set_xdg_geometry(sulfur_window *window, uint32_t width, uint32_t height,
    bool fullscreen, bool maximized)
{
    struct sulfur_wayland_window *native = window->native;
    uint32_t border = decoration_border(window, maximized);
    uint32_t title = native->client_decoration ? DECORATION_TITLE : 0U;
    uint64_t outer_width = (uint64_t)width + 2U * border;
    uint64_t outer_height = (uint64_t)height + title + border;
    if (outer_width > INT32_MAX || outer_height > INT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (native->content_subsurface != NULL) {
        wl_subsurface_set_position(native->content_subsurface, (int32_t)border, (int32_t)title);
    }
    if (native->outer_width != outer_width || native->outer_height != outer_height ||
        window->confirmed.fullscreen != fullscreen || window->confirmed.maximized != maximized) {
        native->decoration_rendered = false;
    }
    sulfur_window_configure(window, width, height, fullscreen, maximized);
    native->outer_width = (uint32_t)outer_width;
    native->outer_height = (uint32_t)outer_height;
    bool server_frame = native->pending_server_decoration && !fullscreen;
    window->confirmed.outer_width = server_frame ? 0U : native->outer_width;
    window->confirmed.outer_height = server_frame ? 0U : native->outer_height;
    return SULFUR_STATUS_SUCCESS;
}

static int32_t geometry_limit(uint32_t content, uint32_t extra)
{
    return content == 0U ? 0 : (int32_t)(content > INT32_MAX - extra
        ? INT32_MAX : content + extra);
}

static uint32_t constrain_dimension(uint32_t size, uint32_t minimum, uint32_t maximum)
{
    if (size < minimum) {
        return minimum;
    }
    if (maximum != 0U && size > maximum) {
        return maximum;
    }
    return size;
}

static void set_size_limits(sulfur_window *window)
{
    struct sulfur_wayland_window *native = window->native;
    const sulfur_window_information *requested = &window->requested;
    uint32_t border = decoration_border(window, window->confirmed.maximized);
    uint32_t extra_width = 2U * border;
    uint32_t extra_height = native->client_decoration ? DECORATION_TITLE + border : 0U;
    uint32_t fixed_width = native->floating ? window->confirmed.logical_width : native->floating_width;
    uint32_t fixed_height = native->floating ? window->confirmed.logical_height : native->floating_height;
    uint32_t min_width = requested->resizable ? requested->min_width : fixed_width;
    uint32_t min_height = requested->resizable ? requested->min_height : fixed_height;
    uint32_t max_width = requested->resizable ? requested->max_width : fixed_width;
    uint32_t max_height = requested->resizable ? requested->max_height : fixed_height;
    if (native->libdecor_frame != NULL) {
        struct sulfur_wayland_context *context = window->context->native;
        struct wayland_libdecor *decor = &context->libdecor;
        if (requested->resizable) {
            decor->frame_set_capabilities(native->libdecor_frame, LIBDECOR_ACTION_RESIZE);
        } else {
            decor->frame_unset_capabilities(native->libdecor_frame, LIBDECOR_ACTION_RESIZE);
        }
        decor->frame_set_min_content_size(native->libdecor_frame, (int)min_width, (int)min_height);
        decor->frame_set_max_content_size(native->libdecor_frame, (int)max_width, (int)max_height);
        return;
    }
    xdg_toplevel_set_min_size(native->toplevel, geometry_limit(min_width, extra_width),
                              geometry_limit(min_height, extra_height));
    xdg_toplevel_set_max_size(native->toplevel, geometry_limit(max_width, extra_width),
                              geometry_limit(max_height, extra_height));
}

static sulfur_status publish_window_event(sulfur_window *window,
                                          sulfur_window_event_kind kind)
{
    sulfur_window_context *context = window->context;
    if (context == NULL || context->events == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_window_event event = {
        .kind = kind, .window = window, .info = window->confirmed,
    };
    sulfur_status status = sulfur_event_enqueue(context->events,
        &sulfur_window_event_type, &event);
    if (context->event_status == SULFUR_STATUS_SUCCESS) {
        context->event_status = status;
    }
    return status;
}

sulfur_status sulfur_window_wayland_close_event(sulfur_window *window)
{
    return publish_window_event(window, SULFUR_WINDOW_CLOSE_REQUESTED);
}

static void xdg_surface_configure_event(void *data, struct xdg_surface *xdg_surface,
                                        uint32_t serial)
{
    sulfur_window *window = data;
    struct sulfur_wayland_window *native = window->native;
    xdg_surface_ack_configure(xdg_surface, serial);
    if (window->confirmed.close_requested) {
        return;
    }
    uint32_t previous_width = window->confirmed.logical_width;
    uint32_t previous_height = window->confirmed.logical_height;
    bool previous_maximized = window->confirmed.maximized;
    bool previous_client_decoration = native->client_decoration;
    bool use_content_surface = window->requested.decorated && !native->pending_server_decoration;
    bool client_decoration = use_content_surface && !native->pending_fullscreen;
    if (use_content_surface != (native->content_surface != NULL)) {
        struct sulfur_wayland_context *context = window->context->native;
        native->presentation_status = destroy_graphics_surface(context, &native->vulkan_content_surface,
                                                               &native->graphics_content_target);
        if (native->presentation_status != SULFUR_STATUS_SUCCESS) {
            native->configured = true;
            return;
        }
        drain_presentations(context, native);
        if (native->content_subsurface != NULL) {
            wl_subsurface_destroy(native->content_subsurface);
            native->content_subsurface = NULL;
        }
        if (native->content_surface != NULL) {
            wl_surface_destroy(native->content_surface);
            native->content_surface = NULL;
        }
        native->content_rendered = false;
        native->decoration_rendered = false;
        if (use_content_surface) {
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
            wl_subsurface_set_desync(native->content_subsurface);
            native->presentation_status = create_graphics_surface(
                context, native->content_surface, &native->vulkan_content_surface,
                &native->graphics_content_target);
            sulfur_graphics_presentation_information presentation;
            if (native->presentation_status == SULFUR_STATUS_SUCCESS) {
                native->presentation_status = sulfur_graphics_target_get_presentation_information(
                    native->graphics_target, &presentation);
            }
            if (native->presentation_status == SULFUR_STATUS_SUCCESS) {
                native->presentation_status = sulfur_graphics_target_set_presentation_preference(
                    native->graphics_content_target, presentation.requested);
            }
            if (native->presentation_status != SULFUR_STATUS_SUCCESS) {
                native->configured = true;
                return;
            }
        }
    }
    native->client_decoration = client_decoration;
    uint32_t border = client_decoration && !native->pending_maximized
        ? DECORATION_BORDER : 0U;
    uint32_t extra_width = 2U * border;
    uint32_t extra_height = client_decoration ? DECORATION_TITLE + border : 0U;
    bool windowed = !native->pending_fullscreen && !native->pending_maximized &&
        !native->pending_constrained && !native->pending_suspended;
    bool was_floating = native->floating;
    native->floating = windowed && !native->pending_resizing;
    bool apply_requested_size = native->floating && native->size_pending;
    bool keep_application_size = native->floating && was_floating && native->application_size;
    uint32_t suggested_width = native->pending_width > extra_width ? native->pending_width - extra_width : 0U;
    uint32_t suggested_height = native->pending_height > extra_height ? native->pending_height - extra_height : 0U;
    uint32_t content_width = windowed ? native->floating_width : previous_width;
    uint32_t content_height = windowed ? native->floating_height : previous_height;
    if (!keep_application_size) {
        if (suggested_width != 0U) {
            content_width = suggested_width;
        }
        if (suggested_height != 0U) {
            content_height = suggested_height;
        }
    }
    if (apply_requested_size) {
        const sulfur_window_information *request = &window->requested;
        content_width = constrain_dimension(request->logical_width, request->min_width, request->max_width);
        content_height = constrain_dimension(request->logical_height, request->min_height, request->max_height);
    }
    native->presentation_status = set_xdg_geometry(window, content_width, content_height,
        native->pending_fullscreen, native->pending_maximized);
    native->configured = true;
    if (native->presentation_status != SULFUR_STATUS_SUCCESS) {
        return;
    }
    if (windowed) {
        native->floating_width = content_width;
        native->floating_height = content_height;
    }
    native->application_size = apply_requested_size || (keep_application_size &&
        (suggested_width != content_width || suggested_height != content_height));
    if (apply_requested_size) {
        native->size_pending = false;
    }
    if (client_decoration != previous_client_decoration ||
        previous_maximized != window->confirmed.maximized || apply_requested_size) {
        set_size_limits(window);
    }
    if (client_decoration != previous_client_decoration) {
        native->decoration_rendered = false;
    }
    window->confirmed.decorated = (native->pending_server_decoration || client_decoration) &&
        !native->pending_fullscreen;
    window->confirmed.decoration_provider = !window->confirmed.decorated
        ? SULFUR_WINDOW_DECORATION_PROVIDER_NONE
        : client_decoration ? SULFUR_WINDOW_DECORATION_PROVIDER_SULFUR
        : SULFUR_WINDOW_DECORATION_PROVIDER_COMPOSITOR;
    if (native->decoration != NULL && (window->requested.decoration_mode == SULFUR_WINDOW_DECORATION_AUTO ||
        window->requested.decoration_mode == SULFUR_WINDOW_DECORATION_LIBDECOR)) {
        if (client_decoration && window->confirmed.decoration_mode != SULFUR_WINDOW_DECORATION_SULFUR) {
            fputs("Sulfur Window: compositor selected client decorations, using the Vulkan frame\n", stderr);
        }
        window->confirmed.decoration_mode = native->pending_server_decoration
            ? SULFUR_WINDOW_DECORATION_AUTO : SULFUR_WINDOW_DECORATION_SULFUR;
    }
    window->confirmed.minimized = native->pending_suspended;
    native->decoration_rendered = false;
    bool size_changed = previous_width != window->confirmed.logical_width ||
        previous_height != window->confirmed.logical_height;
    if (!native->custom_content && window->confirmed.visible && !window->confirmed.minimized && (size_changed ||
                                      previous_client_decoration != client_decoration)) {
        native->presentation_status = sulfur_window_wayland_present_solid(
            window, native->red, native->green, native->blue);
    }
    publish_window_event(window, SULFUR_WINDOW_CONFIGURED);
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
    native->pending_suspended = false;
    native->pending_constrained = false;
    native->pending_resizing = false;
    for (size_t i = 0U; i < states->size / sizeof(uint32_t); ++i) {
        uint32_t state = ((uint32_t *)states->data)[i];
        if (state == XDG_TOPLEVEL_STATE_FULLSCREEN) {
            native->pending_fullscreen = true;
        }
        if (state == XDG_TOPLEVEL_STATE_MAXIMIZED) {
            native->pending_maximized = true;
        }
        if (state == XDG_TOPLEVEL_STATE_SUSPENDED) {
            native->pending_suspended = true;
        }
        if (state == XDG_TOPLEVEL_STATE_TILED_LEFT || state == XDG_TOPLEVEL_STATE_TILED_RIGHT ||
            state == XDG_TOPLEVEL_STATE_TILED_TOP || state == XDG_TOPLEVEL_STATE_TILED_BOTTOM) {
            native->pending_constrained = true;
        }
        if (state == XDG_TOPLEVEL_STATE_RESIZING) {
            native->pending_resizing = true;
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
    if (native->decoration_rendered) {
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
    (void)keyboard;
    struct sulfur_wayland_context *native = data;
    cancel_repeat(native);
    xkb_state_unref(native->key_state);
    native->key_state = NULL;
    if (fd < 0) {
        return;
    }
    if (format == WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 && size > 0U) {
        const char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
        if (map != MAP_FAILED) {
            struct xkb_context *xkb = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
            if (xkb != NULL) {
                size_t length = map[size - 1U] == '\0' ? size - 1U : size;
                struct xkb_keymap *keymap = xkb_keymap_new_from_buffer(xkb, map, length,
                    XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
                if (keymap != NULL) {
                    native->key_state = xkb_state_new(keymap);
                    const char *locale = getenv("LC_ALL");
                    if (locale == NULL || locale[0] == '\0') locale = getenv("LC_CTYPE");
                    if (locale == NULL || locale[0] == '\0') locale = getenv("LANG");
                    if (locale == NULL) locale = "C";
                    xkb_compose_state_unref(native->compose_state);
                    xkb_compose_table_unref(native->compose_table);
                    native->compose_state = NULL;
                    native->compose_table = xkb_compose_table_new_from_locale(xkb,
                        locale, XKB_COMPOSE_COMPILE_NO_FLAGS);
                    if (native->compose_table != NULL)
                        native->compose_state = xkb_compose_state_new(native->compose_table,
                            XKB_COMPOSE_STATE_NO_FLAGS);
                    xkb_keymap_unref(keymap);
                }
                xkb_context_unref(xkb);
            }
            (void)munmap((void *)map, size);
        }
    }
    close(fd);
}

static void keyboard_focus(struct sulfur_wayland_context *context, sulfur_window *window,
                           bool focused)
{
    if (window == NULL) {
        return;
    }
    struct sulfur_wayland_window *native = window->native;
    if (native->focused != focused) {
        native->focused = focused;
        if (native->client_decoration && native->decoration_rendered) {
            native->presentation_status = redraw_decoration(window);
        }
        publish_input(context, window, context->keyboard_id,
                      (sulfur_input_event){.kind = SULFUR_INPUT_FOCUS_CHANGED, .focused = focused});
    }
}

static void keyboard_enter(void *data, struct wl_keyboard *keyboard, uint32_t serial,
                           struct wl_surface *surface, struct wl_array *keys)
{
    (void)keyboard;
    struct sulfur_wayland_context *native = data;
    sulfur_wayland_clipboard_note_serial(native->clipboard, serial);
    sulfur_wayland_clipboard_set_focus(native->clipboard, true);
    sulfur_window *window = window_for_surface(native, surface, false);
    native->keyboard_window = window;
    keyboard_focus(native, window, true);
    for (size_t i = 0U; i < keys->size / sizeof(uint32_t); ++i) {
        uint32_t code = ((const uint32_t *)keys->data)[i];
        if (code == KEY_LEFTSHIFT || code == KEY_RIGHTSHIFT) {
            publish_input(native, window, native->keyboard_id, (sulfur_input_event){
                .kind = SULFUR_INPUT_KEY_PRESSED, .control_index = code, .value = 1.0,
            });
        }
    }
}

static void keyboard_leave(void *data, struct wl_keyboard *keyboard, uint32_t serial,
                           struct wl_surface *surface)
{
    (void)keyboard;
    (void)serial;
    (void)surface;
    struct sulfur_wayland_context *native = data;
    sulfur_wayland_clipboard_set_focus(native->clipboard, false);
    cancel_repeat(native);
    keyboard_focus(native, native->keyboard_window, false);
    native->keyboard_window = NULL;
    native->modifiers = 0U;
}

static void repeat_keyboard_key(void *data)
{
    struct sulfur_wayland_context *native = data;
    native->repeat_timer = 0U;
    if (!native->repeat_held || native->keyboard_window == NULL ||
        native->owner->input == NULL || native->repeat_rate <= 0) {
        return;
    }
    uint32_t key = native->repeat_key;
    publish_input(native, native->keyboard_window, native->keyboard_id, (sulfur_input_event){
        .kind = SULFUR_INPUT_KEY_REPEATED, .control_index = key, .value = 1.0,
    });
    /* A subscriber may dispatch the release, a leave, a keymap change or a new
       press while the repeat is published. Re-arm only if this key is still held
       and nothing else armed a timer in the meantime. */
    if (!native->repeat_held || native->repeat_key != key || native->repeat_timer != 0U ||
        native->keyboard_window == NULL || native->repeat_rate <= 0) {
        return;
    }
    uint64_t interval = (1000000000ULL + (uint32_t)native->repeat_rate - 1U) /
                        (uint32_t)native->repeat_rate;
    sulfur_status status = sulfur_event_loop_after(native->owner->event_loop, interval,
        repeat_keyboard_key, native, &native->repeat_timer);
    if (status != SULFUR_STATUS_SUCCESS) {
        native->owner->event_status = status;
    }
}

static void keyboard_key(void *data, struct wl_keyboard *keyboard, uint32_t serial,
                         uint32_t time, uint32_t key, uint32_t state)
{
    (void)keyboard;
    struct sulfur_wayland_context *native = data;
    if (state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        sulfur_wayland_clipboard_note_serial(native->clipboard, serial);
    }
    if (key > KEY_MAX || native->keyboard_window == NULL || native->keyboard_id == 0U) {
        return;
    }
    bool pressed = state == WL_KEYBOARD_KEY_STATE_PRESSED;
    publish_input(native, native->keyboard_window, native->keyboard_id, (sulfur_input_event){
        .kind = pressed ? SULFUR_INPUT_KEY_PRESSED : SULFUR_INPUT_KEY_RELEASED,
        .control_index = key, .native_timestamp = time, .value = pressed ? 1.0 : 0.0,
    });
    if (!pressed) {
        if (native->repeat_key == key)
            cancel_repeat(native);
    } else if (native->key_state != NULL && native->repeat_rate > 0 &&
        xkb_keymap_key_repeats(xkb_state_get_keymap(native->key_state), key + 8U)) {
        cancel_repeat(native);
        native->repeat_key = key;
        native->repeat_held = true;
        sulfur_status status = sulfur_event_loop_after(native->owner->event_loop,
            (uint64_t)native->repeat_delay * 1000000U, repeat_keyboard_key, native,
            &native->repeat_timer);
        if (status != SULFUR_STATUS_SUCCESS) {
            native->owner->event_status = status;
        }
    }
    if (pressed && native->key_state != NULL) {
        xkb_keysym_t keysym = xkb_state_key_get_one_sym(native->key_state, key + 8U);
        bool modifier_only = keysym == XKB_KEY_Shift_L || keysym == XKB_KEY_Shift_R ||
            keysym == XKB_KEY_Control_L || keysym == XKB_KEY_Control_R ||
            keysym == XKB_KEY_Alt_L || keysym == XKB_KEY_Alt_R ||
            keysym == XKB_KEY_Super_L || keysym == XKB_KEY_Super_R ||
            keysym == XKB_KEY_Caps_Lock;
        bool control_key = (native->modifiers & SULFUR_INPUT_MOD_CONTROL) != 0U;
        if (!modifier_only && !control_key) {
            char utf8[64];
            int length = xkb_keysym_to_utf8(keysym, utf8, sizeof(utf8));
            if (length > 0)
                publish_input(native, native->keyboard_window, native->keyboard_id,
                    (sulfur_input_event){.kind = SULFUR_INPUT_TEXT_COMMITTED,
                        .control_index = key, .native_timestamp = time,
                        .text = utf8, .text_transaction = true});
        }
    }
}

static void keyboard_modifiers(void *data, struct wl_keyboard *keyboard, uint32_t serial,
                               uint32_t depressed, uint32_t latched, uint32_t locked,
                               uint32_t group)
{
    (void)keyboard;
    (void)serial;
    struct sulfur_wayland_context *native = data;
    if (native->key_state == NULL) {
        return;
    }
    (void)xkb_state_update_mask(native->key_state, depressed, latched, locked, 0U, 0U, group);
    static const char *const names[] = {
        XKB_MOD_NAME_SHIFT, XKB_MOD_NAME_CTRL, XKB_MOD_NAME_ALT, XKB_MOD_NAME_LOGO,
        XKB_MOD_NAME_CAPS, XKB_MOD_NAME_NUM,
    };
    uint32_t modifiers = 0U;
    for (size_t i = 0U; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (xkb_state_mod_name_is_active(native->key_state, names[i], XKB_STATE_MODS_EFFECTIVE) > 0) {
            modifiers |= 1U << i;
        }
    }
    native->modifiers = modifiers;
    publish_input(native, native->keyboard_window, native->keyboard_id,
        (sulfur_input_event){.kind = SULFUR_INPUT_MODIFIERS_CHANGED});
}

static void keyboard_repeat_info(void *data, struct wl_keyboard *keyboard,
                                 int32_t rate, int32_t delay)
{
    (void)keyboard;
    struct sulfur_wayland_context *native = data;
    cancel_repeat(native);
    native->repeat_rate = rate;
    native->repeat_delay = delay > 0 ? delay : 0;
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
        if (native->decoration_rendered) {
            native->presentation_status = redraw_decoration(window);
        }
    }
}

static void wayland_pane_cursor(sulfur_pane *pane, bool horizontal, bool active)
{
    if (pane == NULL || pane->window == NULL || pane->window->context == NULL) {
        return;
    }
    struct sulfur_wayland_context *native = pane->window->context->native;
    if (native != NULL && native->cursor_device != NULL && native->pointer_content_window == pane->window) {
        uint32_t shape = !active ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT
            : horizontal ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_EW_RESIZE : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_NS_RESIZE;
        wp_cursor_shape_device_v1_set_shape(native->cursor_device, native->pointer_serial, shape);
    }
}

static void pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
                          struct wl_surface *surface, wl_fixed_t x, wl_fixed_t y)
{
    (void)pointer;
    struct sulfur_wayland_context *context = data;
    context->pointer_window = NULL;
    context->pointer_content_window = NULL;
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
    context->pointer_content_window = window_for_surface(context, surface, true);
    context->content_x = wl_fixed_to_double(x);
    context->content_y = wl_fixed_to_double(y);
    publish_input(context, context->pointer_content_window, context->pointer_id,
        (sulfur_input_event){.kind = SULFUR_INPUT_POINTER_ENTERED,
                             .x = context->content_x, .y = context->content_y});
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
    publish_input(context, context->pointer_content_window, context->pointer_id,
        (sulfur_input_event){.kind = SULFUR_INPUT_POINTER_LEFT,
                             .x = context->content_x, .y = context->content_y});
    context->pointer_content_window = NULL;
    memset(context->scroll, 0, sizeof(context->scroll));
    memset(context->scroll_steps, 0, sizeof(context->scroll_steps));
    if (context->pointer_window != NULL) {
        struct sulfur_wayland_window *native = context->pointer_window->native;
        native->hovered_target = DECORATION_TARGET_NONE;
        native->pressed = false;
        if (native->decoration_rendered) {
            native->presentation_status = redraw_decoration(context->pointer_window);
        }
        context->pointer_window = NULL;
    }
}

static void pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
                           wl_fixed_t x, wl_fixed_t y)
{
    (void)pointer;
    struct sulfur_wayland_context *context = data;
    context->pointer_x = wl_fixed_to_int(x);
    context->pointer_y = wl_fixed_to_int(y);
    context->content_x = wl_fixed_to_double(x);
    context->content_y = wl_fixed_to_double(y);
    publish_input(context, context->pointer_content_window, context->pointer_id,
        (sulfur_input_event){.kind = SULFUR_INPUT_POINTER_MOVED,
            .x = context->content_x, .y = context->content_y, .native_timestamp = time});
    update_hover(context);
}

static void pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial,
                           uint32_t time, uint32_t button, uint32_t state)
{
    (void)pointer;
    struct sulfur_wayland_context *context = data;
    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        sulfur_wayland_clipboard_note_serial(context->clipboard, serial);
    }
    if (context->pointer_content_window != NULL) {
        if (button >= BTN_MOUSE && button < BTN_JOYSTICK) {
            bool pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
            publish_input(context, context->pointer_content_window, context->pointer_id,
                (sulfur_input_event){
                    .kind = pressed ? SULFUR_INPUT_BUTTON_PRESSED : SULFUR_INPUT_BUTTON_RELEASED,
                    .control_index = 2U + button - BTN_MOUSE, .native_timestamp = time,
                    .value = pressed ? 1.0 : 0.0,
                    .x = context->content_x, .y = context->content_y,
                });
        }
        return;
    }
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
            if (native->decoration_rendered) {
                native->presentation_status = redraw_decoration(window);
            }
        }
    } else if (native->pressed) {
        enum decoration_target pressed = native->pressed_target;
        native->pressed = false;
        native->pressed_target = DECORATION_TARGET_NONE;
        if (pressed == DECORATION_TARGET_CLOSE && pressed == target) {
            (void)sulfur_window_request_close(window);
            return;
        }
        if (native->decoration_rendered) {
            native->presentation_status = redraw_decoration(window);
        }
        if (pressed == target) {
            if (pressed == DECORATION_TARGET_MINIMIZE) {
                (void)sulfur_window_request_minimize(window);
            } else if (pressed == DECORATION_TARGET_MAXIMIZE) {
                (void)sulfur_window_set_maximized(window, !window->confirmed.maximized);
            }
        }
    }
}

static void pointer_frame(void *data, struct wl_pointer *pointer)
{
    (void)pointer;
    struct sulfur_wayland_context *native = data;
    for (size_t i = 0U; i < 2U; ++i) {
        double delta = native->scroll_steps[i] != 0 ? native->scroll_steps[i] : native->scroll[i] / 15.0;
        if (delta != 0.0) {
            publish_input(native, native->pointer_content_window, native->pointer_id,
                (sulfur_input_event){.kind = SULFUR_INPUT_SCROLLED, .control_index = i,
                    .value = -delta, .x = native->content_x, .y = native->content_y,
                    .native_timestamp = native->scroll_time});
        }
        native->scroll[i] = 0.0;
        native->scroll_steps[i] = 0;
    }
}

static void pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time,
                         uint32_t axis, wl_fixed_t value)
{
    struct sulfur_wayland_context *native = data;
    if (axis < 2U && native->pointer_content_window != NULL) {
        native->scroll[axis] += wl_fixed_to_double(value);
        native->scroll_time = time;
        if (wl_pointer_get_version(pointer) < WL_POINTER_FRAME_SINCE_VERSION) {
            pointer_frame(native, pointer);
        }
    }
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
    (void)pointer;
    struct sulfur_wayland_context *native = data;
    if (axis < 2U && native->pointer_content_window != NULL) {
        native->scroll_steps[axis] = discrete;
    }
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

static void touch_down(void *data, struct wl_touch *touch, uint32_t serial,
                       uint32_t time, struct wl_surface *surface, int32_t id,
                       wl_fixed_t x, wl_fixed_t y)
{
    (void)touch;
    struct sulfur_wayland_context *native = data;
    sulfur_wayland_clipboard_note_serial(native->clipboard, serial);
    sulfur_window *window = window_for_surface(native, surface, true);
    if (window == NULL || native->touch_id == 0U) {
        return;
    }
    if (native->contact_count >= SIZE_MAX / sizeof(*native->contacts) - 1U) {
        native->owner->event_status = SULFUR_STATUS_INVALID_RANGE;
        return;
    }
    struct wayland_contact *contacts = realloc(native->contacts,
        (native->contact_count + 1U) * sizeof(*native->contacts));
    if (contacts == NULL) {
        native->owner->event_status = SULFUR_STATUS_ALLOCATION_FAILED;
        return;
    }
    native->contacts = contacts;
    native->contacts[native->contact_count++] = (struct wayland_contact){
        window, id, wl_fixed_to_double(x), wl_fixed_to_double(y),
    };
    publish_input(native, window, native->touch_id, (sulfur_input_event){
        .kind = SULFUR_INPUT_CONTACT_BEGAN, .contact_id = (uint32_t)id,
        .x = wl_fixed_to_double(x), .y = wl_fixed_to_double(y), .native_timestamp = time,
    });
}

static void touch_up(void *data, struct wl_touch *touch, uint32_t serial,
                     uint32_t time, int32_t id)
{
    (void)touch;
    (void)serial;
    struct sulfur_wayland_context *native = data;
    for (size_t i = 0U; i < native->contact_count; ++i) {
        struct wayland_contact contact = native->contacts[i];
        if (contact.id == id) {
            publish_input(native, contact.window, native->touch_id, (sulfur_input_event){
                .kind = SULFUR_INPUT_CONTACT_ENDED, .contact_id = (uint32_t)id,
                .x = contact.x, .y = contact.y, .native_timestamp = time,
            });
            native->contacts[i] = native->contacts[--native->contact_count];
            return;
        }
    }
}

static void touch_motion(void *data, struct wl_touch *touch, uint32_t time,
                         int32_t id, wl_fixed_t x, wl_fixed_t y)
{
    (void)touch;
    struct sulfur_wayland_context *native = data;
    for (size_t i = 0U; i < native->contact_count; ++i) {
        struct wayland_contact *contact = &native->contacts[i];
        if (contact->id == id) {
            contact->x = wl_fixed_to_double(x);
            contact->y = wl_fixed_to_double(y);
            publish_input(native, contact->window, native->touch_id, (sulfur_input_event){
                .kind = SULFUR_INPUT_CONTACT_MOVED, .contact_id = (uint32_t)id,
                .x = contact->x, .y = contact->y, .native_timestamp = time,
            });
            return;
        }
    }
}

static void touch_frame(void *data, struct wl_touch *touch)
{
    (void)data;
    (void)touch;
}

static void touch_cancel(void *data, struct wl_touch *touch)
{
    (void)touch;
    cancel_contacts(data, NULL);
}

static const struct wl_touch_listener touch_listener = {
    .down = touch_down,
    .up = touch_up,
    .motion = touch_motion,
    .frame = touch_frame,
    .cancel = touch_cancel,
};

static void libdecor_configure(struct libdecor_frame *frame,
    struct libdecor_configuration *configuration, void *user)
{
    sulfur_window *window = user;
    struct sulfur_wayland_window *native = window->native;
    struct sulfur_wayland_context *context = window->context->native;
    struct wayland_libdecor *decor = &context->libdecor;
    if (window->confirmed.close_requested || native->presentation_status != SULFUR_STATUS_SUCCESS) {
        return;
    }
    enum libdecor_window_state flags = native->libdecor_window_state;
    if (decor->configuration_get_window_state(configuration, &flags)) {
        native->libdecor_window_state = flags;
    }
    bool fullscreen = (flags & LIBDECOR_WINDOW_STATE_FULLSCREEN) != 0;
    bool maximized = (flags & LIBDECOR_WINDOW_STATE_MAXIMIZED) != 0;
    bool floating = (flags & (LIBDECOR_WINDOW_STATE_TILED_LEFT | LIBDECOR_WINDOW_STATE_TILED_RIGHT |
        LIBDECOR_WINDOW_STATE_TILED_TOP | LIBDECOR_WINDOW_STATE_TILED_BOTTOM |
        LIBDECOR_WINDOW_STATE_FULLSCREEN | LIBDECOR_WINDOW_STATE_MAXIMIZED |
        LIBDECOR_WINDOW_STATE_SUSPENDED)) == 0;
    int width = (int)(floating ? native->floating_width : window->confirmed.logical_width);
    int height = (int)(floating ? native->floating_height : window->confirmed.logical_height);
    int configured_width = 0;
    int configured_height = 0;
    if (decor->configuration_get_content_size(configuration, frame,
            &configured_width, &configured_height)) {
        if (configured_width > 0) {
            width = configured_width;
        }
        if (configured_height > 0) {
            height = configured_height;
        }
    }
    bool apply_requested_size = floating && native->size_pending;
    if (apply_requested_size) {
        const sulfur_window_information *request = &window->requested;
        width = (int)constrain_dimension(request->logical_width, request->min_width, request->max_width);
        height = (int)constrain_dimension(request->logical_height, request->min_height, request->max_height);
    }
    struct libdecor_state *state = decor->state_new(width, height);
    if (state == NULL) {
        native->presentation_status = report_libdecor_failure(context, SULFUR_STATUS_ALLOCATION_FAILED,
            "libdecor_state_new", NULL);
        return;
    }
    bool changed_size = window->confirmed.logical_width != (uint32_t)width ||
        window->confirmed.logical_height != (uint32_t)height;
    if (native->content_rendered && (changed_size || window->confirmed.fullscreen != fullscreen)) {
        native->libdecor_waiting_for_content = true;
    }
    native->floating = floating;
    sulfur_window_configure(window, (uint32_t)width, (uint32_t)height, fullscreen, maximized);
    if (apply_requested_size) {
        set_size_limits(window);
    }
    decor->frame_commit(frame, state, configuration);
    decor->state_free(state);
    if (decor->failed) {
        native->presentation_status = SULFUR_STATUS_INITIALIZATION_FAILED;
        return;
    }
    if (!native->configured || !decor->frame_is_visible(frame)) {
        native->applying_libdecor_visibility = true;
        decor->frame_set_visibility(frame, true);
        native->applying_libdecor_visibility = false;
    }
    if (floating) {
        native->floating_width = (uint32_t)width;
        native->floating_height = (uint32_t)height;
        native->size_pending = false;
    }
    window->confirmed.minimized = (flags & LIBDECOR_WINDOW_STATE_SUSPENDED) != 0;
    int offset_x = 0;
    int offset_y = 0;
    if (!fullscreen && decor->frame_is_visible(frame)) {
        decor->frame_translate_coordinate(frame, 0, 0, &offset_x, &offset_y);
    }
    window->confirmed.decorated = !fullscreen && decor->frame_is_visible(frame) &&
        (native->libdecor_commit_requested || offset_x != 0 || offset_y != 0);
    window->confirmed.decoration_provider = fullscreen ? SULFUR_WINDOW_DECORATION_PROVIDER_NONE
        : window->confirmed.decorated ? SULFUR_WINDOW_DECORATION_PROVIDER_LIBDECOR
        : SULFUR_WINDOW_DECORATION_PROVIDER_UNKNOWN;
    window->confirmed.outer_width = fullscreen ? (uint32_t)width : 0U;
    window->confirmed.outer_height = fullscreen ? (uint32_t)height : 0U;
    native->configured = true;
    if (native->libdecor_waiting_for_content && native->graphics_target != NULL && window->confirmed.visible &&
        !window->confirmed.minimized &&
        !native->custom_content) {
        native->presentation_status = sulfur_window_wayland_present_solid(
            window, native->red, native->green, native->blue);
    }
    if (native->graphics_target != NULL) {
        (void)publish_window_event(window, SULFUR_WINDOW_CONFIGURED);
    }
}

static void libdecor_close(struct libdecor_frame *frame, void *user)
{
    (void)frame;
    (void)sulfur_window_request_close(user);
}

static void libdecor_commit(struct libdecor_frame *frame, void *user)
{
    (void)frame;
    sulfur_window *window = user;
    struct sulfur_wayland_window *native = window->native;
    if (!window->confirmed.close_requested) {
        native->libdecor_commit_requested |= !native->applying_libdecor_visibility;
        if (!native->libdecor_waiting_for_content) {
            wl_surface_commit(native->surface);
        }
    }
}

static void libdecor_dismiss_popup(struct libdecor_frame *frame, const char *seat, void *user)
{
    (void)frame;
    (void)seat;
    (void)user;
}

static struct libdecor_frame_interface libdecor_frame_interface = {
    .configure = libdecor_configure,
    .close = libdecor_close,
    .commit = libdecor_commit,
    .dismiss_popup = libdecor_dismiss_popup,
};

static sulfur_status wait_for_configure(sulfur_window *window)
{
    struct sulfur_wayland_context *context = window->context->native;
    struct sulfur_wayland_window *native = window->native;
    struct timespec start;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const char *detail = NULL;
    if (clock_gettime(CLOCK_MONOTONIC, &start) != 0) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
        detail = strerror(errno);
    }
    while (status == SULFUR_STATUS_SUCCESS && !native->configured &&
           native->presentation_status == SULFUR_STATUS_SUCCESS && !window->confirmed.close_requested) {
        if (native->libdecor_frame != NULL && context->libdecor.failed) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
            break;
        }
        status = dispatch_events(window->context, 50);
        if (status == SULFUR_STATUS_SUCCESS && !native->configured && initial_event_timed_out(&start)) {
            status = SULFUR_STATUS_INITIALIZATION_FAILED;
            detail = "Timed out waiting for Wayland";
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = window->confirmed.close_requested ? SULFUR_STATUS_RESOURCE_BUSY : native->presentation_status;
    }
    return status != SULFUR_STATUS_SUCCESS && native->libdecor_frame != NULL
        ? report_libdecor_failure(context, status, "initial configure after libdecor_frame_map", detail) : status;
}

static sulfur_status create_content_surface(sulfur_window *window)
{
    struct sulfur_wayland_context *context = window->context->native;
    struct sulfur_wayland_window *native = window->native;
    native->surface = wl_compositor_create_surface(context->compositor);
    return native->surface != NULL && wl_surface_add_listener(native->surface, &surface_listener, window) == 0
        ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INITIALIZATION_FAILED;
}

static sulfur_status create_libdecor_window(sulfur_window *window, const sulfur_window_configuration *config)
{
    struct sulfur_wayland_context *context = window->context->native;
    struct sulfur_wayland_window *native = window->native;
    struct wayland_libdecor *decor = &context->libdecor;
    sulfur_status status = initialize_libdecor(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = create_content_surface(window);
    if (status != SULFUR_STATUS_SUCCESS) {
        return report_libdecor_failure(context, status, "Wayland content surface creation", NULL);
    }
    struct sulfur_wayland_context *previous = dispatching_libdecor;
    dispatching_libdecor = context;
    native->libdecor_frame = decor->decorate(decor->context, native->surface,
        &libdecor_frame_interface, window);
    dispatching_libdecor = previous;
    if (native->libdecor_frame == NULL || decor->failed) {
        return report_libdecor_failure(context, SULFUR_STATUS_INITIALIZATION_FAILED, "libdecor_decorate", NULL);
    }
    window->confirmed.decoration_mode = SULFUR_WINDOW_DECORATION_LIBDECOR;
    decor->frame_set_title(native->libdecor_frame, config->title);
    decor->frame_set_app_id(native->libdecor_frame, config->app_id);
    set_size_limits(window);
    // libdecor sets a window geometry before each commit. Mutter rejects a geometry committed
    // without a buffer, so the first content presentation makes the first commit.
    native->libdecor_waiting_for_content = true;
    decor->frame_map(native->libdecor_frame);
    status = wait_for_configure(window);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!window->confirmed.fullscreen && !window->confirmed.decorated) {
        return report_libdecor_failure(context, SULFUR_STATUS_UNSUPPORTED, "native frame selection",
            "No server decorations and no observable client decoration activity after the initial configure");
    }
    if (config->maximized) {
        decor->frame_set_maximized(native->libdecor_frame);
    }
    if (config->fullscreen) {
        decor->frame_set_fullscreen(native->libdecor_frame, NULL);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status present_libdecor_window(sulfur_window *window, bool visible)
{
    struct sulfur_wayland_context *context = window->context->native;
    struct sulfur_wayland_window *native = window->native;
    sulfur_status status = create_graphics_surface(context, native->surface,
        &native->vulkan_surface, &native->graphics_target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return report_libdecor_failure(context, status, "Vulkan content surface creation", NULL);
    }
    if (visible) {
        status = sulfur_window_wayland_present_solid(window, 32U, 32U, 32U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return report_libdecor_failure(context, status, "initial Vulkan presentation", NULL);
        }
    }
    return publish_window_event(window, SULFUR_WINDOW_CONFIGURED);
}

sulfur_status sulfur_window_wayland_create(sulfur_window *window,
                                           const sulfur_window_configuration *config)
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
    native->floating_width = config->width;
    native->floating_height = config->height;
    native->can_maximize = true;
    native->can_minimize = true;
    const bool prefer_native = config->decoration_mode == SULFUR_WINDOW_DECORATION_AUTO ||
        config->decoration_mode == SULFUR_WINDOW_DECORATION_LIBDECOR;
    sulfur_window_decoration_mode mode = prefer_native ? SULFUR_WINDOW_DECORATION_AUTO : config->decoration_mode;
    if (prefer_native && context->decoration_manager == NULL) {
        const sulfur_window_information initial = window->confirmed;
        sulfur_status status = create_libdecor_window(window, config);
        if (status == SULFUR_STATUS_SUCCESS) {
            return present_libdecor_window(window, config->visible);
        }
        if (wl_display_get_error(context->display) != 0 || window->confirmed.close_requested ||
            (status != SULFUR_STATUS_UNSUPPORTED && status != SULFUR_STATUS_INITIALIZATION_FAILED &&
             status != SULFUR_STATUS_TRANSFER_FAILED)) {
            return status;
        }
        if (native->libdecor_frame != NULL) {
            if (!context->libdecor.failed) {
                context->libdecor.frame_unref(native->libdecor_frame);
            } else {
                return status;
            }
            native->libdecor_frame = NULL;
            native->libdecor_waiting_for_content = false;
        }
        if (native->surface != NULL) {
            wl_surface_destroy(native->surface);
            native->surface = NULL;
        }
        native->configured = false;
        native->presentation_status = SULFUR_STATUS_SUCCESS;
        window->confirmed = initial;
        sulfur_window_configure(window, config->width, config->height, config->fullscreen, config->maximized);
        fprintf(stderr, "Sulfur Window: using Vulkan decorations for the native request (%s)\n",
            sulfur_status_string(status));
        mode = SULFUR_WINDOW_DECORATION_SULFUR;
    }
    sulfur_status surface_status = create_content_surface(window);
    if (surface_status != SULFUR_STATUS_SUCCESS) {
        return surface_status;
    }
    window->confirmed.decoration_mode = mode;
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
            prefer_native
                ? ZXDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE
                : ZXDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
    }
    sulfur_status graphics_status = create_graphics_surface(
        context, native->surface, &native->vulkan_surface, &native->graphics_target);
    if (graphics_status != SULFUR_STATUS_SUCCESS) {
        return graphics_status;
    }
    xdg_toplevel_set_title(native->toplevel, config->title);
    xdg_toplevel_set_app_id(native->toplevel, config->app_id);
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
    sulfur_status status = wait_for_configure(window);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (native->decoration != NULL && !native->decoration_configured) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    if (config->visible) {
        return sulfur_window_wayland_present_solid(window, 32U, 32U, 32U);
    }
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_window_wayland_stop(sulfur_window *window)
{
    if (window == NULL || window->native == NULL) {
        return;
    }
    struct sulfur_wayland_window *native = window->native;
    struct sulfur_wayland_context *context = window->context->native;
    if (getenv("SULFUR_WSI_TRACE") != NULL) {
        struct timespec timestamp = {0};
        (void)clock_gettime(CLOCK_MONOTONIC, &timestamp);
        fprintf(stderr, "Sulfur WSI %jd.%09ld window=%" PRIu64 " stop close=%d content=%p outer=%p\n",
            (intmax_t)timestamp.tv_sec, timestamp.tv_nsec, window->confirmed.id,
            window->confirmed.close_requested, (void *)native->graphics_content_target,
            (void *)native->graphics_target);
        fflush(stderr);
    }
    native->pressed = false;
    native->pressed_target = DECORATION_TARGET_NONE;
    native->hovered_target = DECORATION_TARGET_NONE;
    if (context->pointer_window == window) {
        context->pointer_window = NULL;
    }
    if (context->pointer_content_window == window) {
        publish_input(context, window, context->pointer_id,
                      (sulfur_input_event){.kind = SULFUR_INPUT_POINTER_LEFT});
        context->pointer_content_window = NULL;
        memset(context->scroll, 0, sizeof(context->scroll));
        memset(context->scroll_steps, 0, sizeof(context->scroll_steps));
    }
    if (context->keyboard_window == window) {
        cancel_repeat(context);
        publish_input(context, window, context->keyboard_id,
                      (sulfur_input_event){.kind = SULFUR_INPUT_FOCUS_CHANGED});
        context->keyboard_window = NULL;
        context->modifiers = 0U;
    }
    cancel_contacts(context, window);
    if (native->graphics_content_target != NULL) {
        native->graphics_content_target->closing = true;
        sulfur_graphics_target_cancel_frame(native->graphics_content_target);
    }
    if (native->graphics_target != NULL) {
        native->graphics_target->closing = true;
        sulfur_graphics_target_cancel_frame(native->graphics_target);
    }
    for (size_t i = 0U; i < window->pane_count; ++i) {
        sulfur_graphics_target *target = window->panes[i]->buffer_target;
        if (target != NULL) {
            target->closing = true;
            sulfur_graphics_target_cancel_frame(target);
        }
    }
}

sulfur_status sulfur_window_wayland_destroy(sulfur_window *window)
{
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    struct sulfur_wayland_window *native = window->native;
    struct sulfur_wayland_context *context = window->context->native;
    sulfur_status first = destroy_graphics_surface(context, &native->vulkan_content_surface,
                                                   &native->graphics_content_target);
    if (native->graphics_content_target != NULL) {
        return first;
    }
    sulfur_status status = destroy_graphics_surface(context, &native->vulkan_surface, &native->graphics_target);
    if (first == SULFUR_STATUS_SUCCESS) {
        first = status;
    }
    if (native->graphics_target != NULL) {
        return first;
    }
    if (native->title_icon != NULL) {
        sulfur_graphics_texture_release_idle(native->title_icon);
    }
    drain_presentations(context, native);
    if (native->content_subsurface != NULL) {
        wl_subsurface_destroy(native->content_subsurface);
    }
    if (native->content_surface != NULL) {
        wl_surface_destroy(native->content_surface);
    }
    if (native->libdecor_frame != NULL && !context->libdecor.failed) {
        context->libdecor.frame_unref(native->libdecor_frame);
    }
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
    if (wl_display_flush(context->display) < 0 && errno != EAGAIN && first == SULFUR_STATUS_SUCCESS) {
        first = SULFUR_STATUS_TRANSFER_FAILED;
    }
    return first;
}

static sulfur_status wayland_event_status(sulfur_window_context *context)
{
    struct sulfur_wayland_context *native = context->native;
    for (size_t i = 0U; i < context->window_count; ++i) {
        sulfur_window *window = context->windows[i];
        struct sulfur_wayland_window *state = window->native;
        if (state != NULL && native->libdecor.failed && state->libdecor_frame != NULL &&
            state->configured && !window->confirmed.close_requested) {
            (void)sulfur_window_request_close(window);
        }
        if (state != NULL && state->presentation_status != SULFUR_STATUS_SUCCESS) {
            return state->presentation_status;
        }
    }
    return native->output_status != SULFUR_STATUS_SUCCESS ? native->output_status : context->event_status;
}

static int dispatch_pending(struct sulfur_wayland_context *native)
{
    struct sulfur_wayland_context *previous = dispatching_libdecor;
    dispatching_libdecor = native;
    int dispatched = wl_display_dispatch_pending(native->display);
    dispatching_libdecor = previous;
    return dispatched;
}

static sulfur_status wayland_source_prepare(void *user, uint32_t *interest)
{
    sulfur_window_context *context = user;
    struct sulfur_wayland_context *native = context->native;
    if (native == NULL || native->display == NULL || interest == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    context->event_status = SULFUR_STATUS_SUCCESS;
    sulfur_status status = dispatch_libdecor(native);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    while (wl_display_prepare_read(native->display) != 0) {
        if (dispatch_pending(native) < 0) {
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    native->read_prepared = true;
    *interest = SULFUR_EVENT_READABLE;
    if (wl_display_flush(native->display) < 0) {
        if (errno == EAGAIN) {
            *interest |= SULFUR_EVENT_WRITABLE;
        } else {
            wl_display_cancel_read(native->display);
            native->read_prepared = false;
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    return wayland_event_status(context);
}

static void wayland_source_cancel(void *user)
{
    sulfur_window_context *context = user;
    struct sulfur_wayland_context *native = context->native;
    if (native != NULL && native->read_prepared) {
        wl_display_cancel_read(native->display);
        native->read_prepared = false;
    }
}

static sulfur_status wayland_source_ready(void *user, uint32_t readiness)
{
    sulfur_window_context *context = user;
    struct sulfur_wayland_context *native = context->native;
    if (native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!native->read_prepared) {
        if ((readiness & SULFUR_EVENT_ERROR) != 0U) return SULFUR_STATUS_INITIALIZATION_FAILED;
        return wayland_event_status(context);
    }
    if ((readiness & SULFUR_EVENT_WRITABLE) != 0U) {
        if (wl_display_flush(native->display) < 0 && errno != EAGAIN) {
            wayland_source_cancel(context);
            return SULFUR_STATUS_INITIALIZATION_FAILED;
        }
    }
    if ((readiness & SULFUR_EVENT_READABLE) == 0U) {
        wayland_source_cancel(context);
        return (readiness & SULFUR_EVENT_ERROR) == 0U
            ? context->event_status : SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    native->read_prepared = false;
    if (wl_display_read_events(native->display) < 0 || dispatch_pending(native) < 0) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    sulfur_status status = dispatch_libdecor(native);
    return status == SULFUR_STATUS_SUCCESS ? wayland_event_status(context) : status;
}

static sulfur_status dispatch_events(sulfur_window_context *context, int timeout)
{
    uint32_t interest = 0U;
    sulfur_status status = wayland_source_prepare(context, &interest);
    if (status != SULFUR_STATUS_SUCCESS) {
        wayland_source_cancel(context);
        return status;
    }
    struct sulfur_wayland_context *native = context->native;
    struct pollfd descriptors[2] = {
        {.fd = wl_display_get_fd(native->display),
         .events = POLLIN | ((interest & SULFUR_EVENT_WRITABLE) ? POLLOUT : 0)},
        {.fd = -1, .events = POLLIN},
    };
    if (native->libdecor.context != NULL && !native->libdecor.failed &&
        native->libdecor.fd != descriptors[0].fd) {
        descriptors[1].fd = native->libdecor.fd;
    }
    int result = poll(descriptors, 2U, timeout);
    if (result <= 0) {
        wayland_source_cancel(context);
        return result == 0 || errno == EINTR ? SULFUR_STATUS_SUCCESS
                                             : SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    uint32_t readiness = 0U;
    if ((descriptors[0].revents & POLLIN) != 0) {
        readiness |= SULFUR_EVENT_READABLE;
    }
    if ((descriptors[0].revents & POLLOUT) != 0) {
        readiness |= SULFUR_EVENT_WRITABLE;
    }
    if ((descriptors[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
        readiness |= SULFUR_EVENT_ERROR;
    }
    status = wayland_source_ready(context, readiness);
    if (status == SULFUR_STATUS_SUCCESS && descriptors[1].revents != 0) {
        status = libdecor_source_ready(native,
            (descriptors[1].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0
                ? SULFUR_EVENT_ERROR : SULFUR_EVENT_READABLE);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = wayland_event_status(context);
        }
    }
    return status;
}

sulfur_status sulfur_window_wayland_attach_event_loop(sulfur_window_context *context,
                                                       sulfur_event_loop *loop,
                                                       sulfur_event_source *source)
{
    struct sulfur_wayland_context *native = context->native;
    if (native == NULL || native->display == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = sulfur_event_loop_add_source(loop, wl_display_get_fd(native->display),
        SULFUR_EVENT_READABLE, wayland_source_prepare, wayland_source_ready,
        wayland_source_cancel, context, source);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = attach_libdecor_source(native, loop);
        if (status != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_event_loop_remove_source(loop, *source);
        }
    }
    return status;
}

sulfur_status sulfur_window_wayland_detach_event_loop(sulfur_window_context *context)
{
    struct sulfur_wayland_context *native = context->native;
    if (native->libdecor.source != 0U) {
        sulfur_status status = sulfur_event_loop_remove_source(context->event_loop, native->libdecor.source);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        native->libdecor.source = 0U;
    }
    return sulfur_event_loop_remove_source(context->event_loop, context->event_source);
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
    if (native->libdecor_frame != NULL) {
        struct sulfur_wayland_context *context = window->context->native;
        context->libdecor.frame_set_title(native->libdecor_frame, window->requested.title);
        return flush_window(window);
    }
    xdg_toplevel_set_title(native->toplevel, window->requested.title);
    if (native->client_decoration && native->decoration_rendered) {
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
    if (native->libdecor_frame != NULL) {
        struct sulfur_wayland_context *context = window->context->native;
        struct wayland_libdecor *decor = &context->libdecor;
        struct libdecor_state *state = decor->state_new((int)window->confirmed.logical_width,
            (int)window->confirmed.logical_height);
        if (state == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        decor->frame_commit(native->libdecor_frame, state, NULL);
        decor->state_free(state);
    }
    if (!native->libdecor_waiting_for_content &&
        (native->content_surface == NULL || native->decoration_rendered)) {
        wl_surface_commit(native->surface);
    }
    if (native->client_decoration && native->decoration_rendered) {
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
    struct sulfur_wayland_context *context = window->context->native;
    struct wl_output *output = find_output(context, native->fullscreen_display);
    if (native->libdecor_frame != NULL) {
        if (window->requested.fullscreen) {
            context->libdecor.frame_set_fullscreen(native->libdecor_frame, output);
        } else {
            context->libdecor.frame_unset_fullscreen(native->libdecor_frame);
        }
        return flush_window(window);
    }
    if (window->requested.fullscreen) {
        xdg_toplevel_set_fullscreen(native->toplevel, output);
    } else {
        xdg_toplevel_unset_fullscreen(native->toplevel);
    }
    return flush_window(window);
}

sulfur_status sulfur_window_wayland_set_maximized(sulfur_window *window)
{
    struct sulfur_wayland_window *native = window->native;
    if (native->libdecor_frame != NULL) {
        struct sulfur_wayland_context *context = window->context->native;
        if (window->requested.maximized) {
            context->libdecor.frame_set_maximized(native->libdecor_frame);
        } else {
            context->libdecor.frame_unset_maximized(native->libdecor_frame);
        }
        return flush_window(window);
    }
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
    if (native->libdecor_frame != NULL) {
        struct sulfur_wayland_context *context = window->context->native;
        context->libdecor.frame_set_minimized(native->libdecor_frame);
    } else {
        if (!native->can_minimize) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        xdg_toplevel_set_minimized(native->toplevel);
    }
    return flush_window(window);
}

static sulfur_graphics_color graphics_color(uint32_t rgb)
{
    return (sulfur_graphics_color){
        .red = (float)((rgb >> 16U) & 255U) / 255.0f,
        .green = (float)((rgb >> 8U) & 255U) / 255.0f,
        .blue = (float)(rgb & 255U) / 255.0f,
        .alpha = 1.0f,
    };
}

static sulfur_status draw_button(sulfur_graphics_target *target,
                                  const sulfur_window *window,
                                  enum decoration_target button, float x,
                                  sulfur_graphics_color foreground)
{
    const struct sulfur_wayland_window *native = window->native;
    bool hovered = native->hovered_target == button;
    bool pressed = native->pressed && native->pressed_target == button && hovered;
    uint32_t background = native->focused ? 0x0031363eU : 0x003a3e44U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (hovered) {
        background = button == DECORATION_TARGET_CLOSE
            ? (pressed ? 0x008c343cU : 0x00a84750U)
            : (pressed ? 0x005d646eU : 0x00484e57U);
        status = sulfur_graphics_fill_rounded_rect(target, x + 2.0f, 4.0f,
                                                    32.0f, 32.0f, 6.0f,
                                                    graphics_color(background));
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    float center_x = x + 18.0f;
    if (button == DECORATION_TARGET_MINIMIZE) {
        return sulfur_graphics_stroke_line(target, center_x - 5.0f, 21.0f,
                                            center_x + 5.0f, 21.0f, 1.4f,
                                            foreground);
    }
    if (button == DECORATION_TARGET_MAXIMIZE) {
        if (window->confirmed.maximized) {
            status = sulfur_graphics_stroke_rect(target, center_x - 3.0f, 14.5f,
                                                  9.0f, 8.0f, 1.35f, foreground);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_fill_rect(target, center_x - 6.0f, 17.0f,
                                                    9.0f, 8.0f,
                                                    graphics_color(background));
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_stroke_rect(target, center_x - 6.0f,
                                                      17.0f, 9.0f, 8.0f, 1.35f,
                                                      foreground);
            }
        } else {
            status = sulfur_graphics_stroke_rect(target, center_x - 5.0f, 15.0f,
                                                  10.0f, 9.0f, 1.35f, foreground);
        }
        return status;
    }
    if (button == DECORATION_TARGET_CLOSE) {
        status = sulfur_graphics_stroke_line(target, center_x - 4.5f, 15.5f,
                                              center_x + 4.5f, 24.5f, 1.5f,
                                              foreground);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_stroke_line(target, center_x + 4.5f, 15.5f,
                                                  center_x - 4.5f, 24.5f, 1.5f,
                                                  foreground);
        }
    }
    return status;
}

static sulfur_status draw_decoration_chrome(sulfur_window *window, sulfur_graphics_target *target)
{
    struct sulfur_wayland_window *native = window->native;
    struct sulfur_wayland_context *context = window->context->native;
    uint32_t title = native->focused ? 0x0031363eU : 0x003a3e44U;
    uint32_t foreground = native->focused ? 0x00f0f2f4U : 0x00b9bec5U;
    sulfur_status status = sulfur_graphics_fill_rect(target, 0.0f, 0.0f,
        (float)native->outer_width, (float)DECORATION_TITLE, graphics_color(title));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_fill_rect(target, 0.0f,
                                           (float)DECORATION_TITLE - 1.0f,
                                           (float)native->outer_width, 1.0f,
                                           graphics_color(0x00454b54U));
    }
    uint32_t border = decoration_border(window, window->confirmed.maximized);
    float right = (float)native->outer_width - (float)border;
    if (status == SULFUR_STATUS_SUCCESS && right >= 3.0f * DECORATION_BUTTON) {
        if (native->can_minimize) {
            status = draw_button(target, window, DECORATION_TARGET_MINIMIZE,
                                 right - 3.0f * DECORATION_BUTTON,
                                 graphics_color(foreground));
        }
        if (status == SULFUR_STATUS_SUCCESS && native->can_maximize &&
            window->requested.resizable) {
            status = draw_button(target, window, DECORATION_TARGET_MAXIMIZE,
                                 right - 2.0f * DECORATION_BUTTON,
                                 graphics_color(foreground));
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = draw_button(target, window, DECORATION_TARGET_CLOSE,
                                 right - DECORATION_BUTTON,
                                 graphics_color(foreground));
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        float baseline = sulfur_graphics_text_baseline(
            context->graphics, 0.0f, (float)DECORATION_TITLE, 13.5f);
        float title_x = 16.f;
        if (native->title_icon != NULL && right >= 3.0f * DECORATION_BUTTON + 56.f) {
            const sulfur_graphics_texture *icon = native->title_icon;
            const float largest = (float)(icon->width > icon->height ? icon->width : icon->height);
            const float width = 20.f * icon->width / largest;
            const float height = 20.f * icon->height / largest;
            status = sulfur_graphics_draw_masked(target, 16.f + .5f * (20.f - width),
                .5f * (DECORATION_TITLE - height), width, height, native->title_icon, SULFUR_GRAPHICS_FILTER_LINEAR,
                NULL, SULFUR_GRAPHICS_FILTER_NEAREST, SULFUR_GRAPHICS_MASK_ALPHA, 1.f);
            title_x = 44.f;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            const float available = right - 3.0f * DECORATION_BUTTON - title_x - 16.f;
            status = sulfur_graphics_draw_text(target, window->requested.title, title_x, baseline, 13.5f,
                available > 0.0f ? available : 0.0f, graphics_color(foreground));
        }
    }
    return status;
}

static sulfur_status redraw_decoration(sulfur_window *window)
{
    struct sulfur_wayland_window *native = window->native;
    if (window->confirmed.close_requested || native->content_surface == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_graphics_target *target = native->graphics_target;
    float scale = (float)window->confirmed.display_scale;
    sulfur_status status = sulfur_graphics_begin(target, native->outer_width, native->outer_height, scale);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t base = native->focused ? 0x002d323aU : 0x00363a40U;
    status = sulfur_graphics_clear(target, graphics_color(base));
    if (status == SULFUR_STATUS_SUCCESS && native->client_decoration) {
        status = draw_decoration_chrome(window, target);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_target_cancel_frame(target);
        return status;
    }
    if (wl_surface_get_version(native->surface) >= 3U) {
        wl_surface_set_buffer_scale(native->surface, (int32_t)scale);
    }
    status = sulfur_graphics_present_result(target, &native->decoration_rendered);
    (void)clock_gettime(CLOCK_MONOTONIC, &native->last_presented);
    return status;
}

sulfur_status sulfur_window_set_title_icon(sulfur_window *window, const sulfur_image *image)
{
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    struct sulfur_wayland_window *native = window->native;
    if (!native->client_decoration) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_graphics_texture *replacement = NULL;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (image != NULL) {
        struct sulfur_wayland_context *context = window->context->native;
        status = sulfur_graphics_texture_create_from_image(context->graphics, image, &replacement);
    }
    if (status == SULFUR_STATUS_SUCCESS && native->title_icon != NULL) {
        status = sulfur_graphics_texture_destroy(native->title_icon);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (replacement != NULL) {
            sulfur_graphics_texture_release_idle(replacement);
        }
        return status;
    }
    native->title_icon = replacement;
    native->decoration_rendered = false;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status create_icon_buffer(struct wl_shm *shm, const sulfur_image *image, struct wl_buffer **buffer)
{
    sulfur_image_information info;
    const uint8_t *pixels;
    sulfur_status status = sulfur_image_get_information(image, &info);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_image_get_pixels(image, &pixels);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (info.color_encoding != SULFUR_IMAGE_COLOR_SRGB) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const uint32_t edge = info.width > info.height ? info.width : info.height;
    const uint64_t pixel_count = (uint64_t)edge * edge;
    if (pixel_count > INT32_MAX / 4U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const int32_t stride = (int32_t)(edge * 4U);
    const int32_t bytes = (int32_t)(pixel_count * 4U);
    const int fd = memfd_create("sulfur-toplevel-icon", MFD_CLOEXEC);
    if (fd < 0) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (posix_fallocate(fd, 0, bytes) != 0) {
        close(fd);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint8_t *mapped = mmap(NULL, (size_t)bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapped == MAP_FAILED) {
        close(fd);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const uint32_t left = (edge - info.width) / 2U, top = (edge - info.height) / 2U;
    for (uint32_t y = 0; y < info.height; ++y) {
        const uint8_t *source = pixels + (size_t)y * info.stride;
        uint8_t *destination = mapped + (size_t)(top + y) * (size_t)stride + (size_t)left * 4U;
        for (uint32_t x = 0; x < info.width; ++x, source += 4, destination += 4) {
            const unsigned alpha = source[3];
            destination[0] = (uint8_t)((source[2] * alpha + 127U) / 255U);
            destination[1] = (uint8_t)((source[1] * alpha + 127U) / 255U);
            destination[2] = (uint8_t)((source[0] * alpha + 127U) / 255U);
            destination[3] = (uint8_t)alpha;
        }
    }
    munmap(mapped, (size_t)bytes);
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, bytes);
    close(fd);
    if (pool == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *buffer = wl_shm_pool_create_buffer(pool, 0, (int32_t)edge, (int32_t)edge, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    return *buffer == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_set_application_icon(sulfur_window *window, const sulfur_image *image)
{
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    struct sulfur_wayland_context *context = window->context->native;
    struct sulfur_wayland_window *native = window->native;
    struct xdg_toplevel *toplevel = native->toplevel;
    if (toplevel == NULL && native->libdecor_frame != NULL && context->libdecor.frame_get_xdg_toplevel != NULL &&
        !context->libdecor.failed) {
        toplevel = context->libdecor.frame_get_xdg_toplevel(native->libdecor_frame);
    }
    if (toplevel == NULL || context->icon_manager == NULL || (image != NULL && context->shm == NULL)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (image == NULL) {
        xdg_toplevel_icon_manager_v1_set_icon(context->icon_manager, toplevel, NULL);
        return flush_window(window);
    }
    struct wl_buffer *buffer = NULL;
    const sulfur_status status = create_icon_buffer(context->shm, image, &buffer);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    struct xdg_toplevel_icon_v1 *icon = xdg_toplevel_icon_manager_v1_create_icon(context->icon_manager);
    if (icon == NULL) {
        wl_buffer_destroy(buffer);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    xdg_toplevel_icon_v1_add_buffer(icon, buffer, 1);
    xdg_toplevel_icon_manager_v1_set_icon(context->icon_manager, toplevel, icon);
    xdg_toplevel_icon_v1_destroy(icon);
    wl_buffer_destroy(buffer);
    return flush_window(window);
}

sulfur_status sulfur_window_wayland_present_solid(sulfur_window *window,
                                                   uint32_t red, uint32_t green,
                                                   uint32_t blue)
{
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    struct sulfur_wayland_window *native = window->native;
    sulfur_graphics_target *target = native->content_surface != NULL
        ? native->graphics_content_target : native->graphics_target;
    float scale = (float)window->confirmed.display_scale;
    uint32_t width = window->confirmed.logical_width;
    uint32_t height = window->confirmed.logical_height;
    sulfur_status status = sulfur_graphics_begin(target, width, height, scale);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t color = ((red & 255U) << 16U) | ((green & 255U) << 8U) | (blue & 255U);
    status = sulfur_graphics_clear(target, graphics_color(color));
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_target_cancel_frame(target);
        return status;
    }
    native->custom_content = false;
    native->red = red;
    native->green = green;
    native->blue = blue;
    bool presented;
    return sulfur_window_frame_present(window, &presented);
}

sulfur_status sulfur_window_context_get_graphics(sulfur_window_context *context,
                                                  sulfur_graphics_context **graphics)
{
    if (context == NULL || context->native == NULL || graphics == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct sulfur_wayland_context *native = context->native;
    *graphics = native->graphics;
    return SULFUR_STATUS_SUCCESS;
}

size_t sulfur_window_display_count(const sulfur_window_context *context)
{
    const struct sulfur_wayland_context *native = context != NULL ? context->native : NULL;
    if (native == NULL) {
        return 0U;
    }
    size_t count = 0U;
    const struct wayland_output *display;
    wl_list_for_each(display, &native->outputs, link) {
        ++count;
    }
    return count;
}

sulfur_status sulfur_window_get_display(const sulfur_window_context *context,
    size_t index, sulfur_window_display_information *info)
{
    if (context == NULL || context->native == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const struct sulfur_wayland_context *native = context->native;
    const struct wayland_output *display;
    wl_list_for_each(display, &native->outputs, link) {
        if (index == 0U) {
            *info = display->info;
            return SULFUR_STATUS_SUCCESS;
        }
        --index;
    }
    return SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_window_frame_begin(sulfur_window *window,
                                         sulfur_graphics_target **target)
{
    if (window == NULL || window->native == NULL || target == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *target = NULL;
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    struct sulfur_wayland_window *native = window->native;
    sulfur_graphics_target *content = native->content_surface != NULL
        ? native->graphics_content_target : native->graphics_target;
    if (content == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    for (size_t i = 0U; i < window->pane_count; ++i) {
        sulfur_pane *pane = window->panes[i];
        if (pane->has_layout && pane->parent == NULL) {
            sulfur_status layout = sulfur_pane_resolve_layout(pane);
            if (layout != SULFUR_STATUS_SUCCESS) {
                return layout;
            }
        }
    }
    sulfur_status status = sulfur_graphics_begin(content,
        window->confirmed.logical_width, window->confirmed.logical_height,
        (float)window->confirmed.display_scale);
    if (status == SULFUR_STATUS_SUCCESS) {
        for (size_t i = 0U; i < window->pane_count; ++i) {
            sulfur_pane *pane = window->panes[i];
            float preference = pane->retention_override_set
                ? pane->retention_override : content->context->retention_preference;
            if (!pane->buffered && pane->policy_buffered &&
                (!pane->visible || preference == 0.0f) &&
                sulfur_window_pane_release_buffer(pane) == SULFUR_STATUS_SUCCESS) {
                pane->policy_buffered = false;
            }
        }
        native->custom_content = true;
        *target = content;
    }
    return status;
}

sulfur_status sulfur_window_frame_end(sulfur_window *window)
{
    bool presented;
    return sulfur_window_frame_present(window, &presented);
}

sulfur_status sulfur_window_frame_present(sulfur_window *window, bool *presented)
{
    if (presented == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *presented = false;
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_SUCCESS;
    }
    struct sulfur_wayland_window *native = window->native;
    sulfur_graphics_target *target = native->content_surface != NULL
        ? native->graphics_content_target : native->graphics_target;
    struct wl_surface *surface = native->content_surface != NULL
        ? native->content_surface : native->surface;
    if (target == NULL || surface == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (sulfur_graphics_target_cancel_stale_frame(target,
        window->confirmed.logical_width, window->confirmed.logical_height,
        (float)window->confirmed.display_scale)) {
        return flush_window(window);
    }
    if (wl_surface_get_version(surface) >= 3U) {
        wl_surface_set_buffer_scale(surface,
                                    (int32_t)window->confirmed.display_scale);
    }
    bool synchronized = native->content_subsurface != NULL && !native->decoration_rendered;
    if (synchronized) {
        wl_subsurface_set_sync(native->content_subsurface);
    }
    bool content_presented;
    sulfur_status status = sulfur_graphics_present_result(target, &content_presented);
    if (content_presented && synchronized) {
        sulfur_status decoration = redraw_decoration(window);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = decoration;
        }
    }
    if (synchronized) {
        wl_subsurface_set_desync(native->content_subsurface);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (size_t i = 0U; i < window->pane_count;) {
        sulfur_pane *pane = window->panes[i];
        if (pane->destroy_pending && pane->buffer_target != NULL &&
            pane->buffer_target->offscreen_texture != NULL &&
            pane->buffer_target->offscreen_texture->frame_references == 0U) {
            sulfur_pane_destroy(pane);
        } else {
            ++i;
        }
    }
    if (!content_presented) {
        return flush_window(window);
    }
    native->content_rendered = true;
    (void)clock_gettime(CLOCK_MONOTONIC, &native->last_presented);
    native->libdecor_waiting_for_content = false;
    status = flush_window(window);
    if (status == SULFUR_STATUS_SUCCESS) {
        *presented = native->content_surface == NULL || native->decoration_rendered;
        window->confirmed.visible |= *presented;
    }
    return status;
}


static sulfur_graphics_target *wayland_pane_window_target(sulfur_pane *pane)
{
    struct sulfur_wayland_window *native = pane->window->native;
    return native->content_surface != NULL ? native->graphics_content_target
                                          : native->graphics_target;
}

sulfur_status sulfur_window_get_presentation_information(const sulfur_window *window,
    sulfur_graphics_presentation_information *info)
{
    if (window == NULL || window->native == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const struct sulfur_wayland_window *native = window->native;
    sulfur_status status = sulfur_graphics_target_get_presentation_information(native->graphics_target, info);
    if (status == SULFUR_STATUS_SUCCESS && native->graphics_content_target != NULL) {
        bool frame_pending = info->change_pending;
        status = sulfur_graphics_target_get_presentation_information(native->graphics_content_target, info);
        if (status == SULFUR_STATUS_SUCCESS) {
            info->change_pending |= frame_pending;
        }
    }
    return status;
}

sulfur_status sulfur_window_set_presentation_preference(sulfur_window *window,
    sulfur_graphics_presentation_preference preference)
{
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    struct sulfur_wayland_window *native = window->native;
    sulfur_graphics_presentation_information frame_info;
    sulfur_status status = sulfur_graphics_target_get_presentation_information(native->graphics_target, &frame_info);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_target_set_presentation_preference(native->graphics_target, preference);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    bool changed = frame_info.requested != preference;
    if (native->graphics_content_target != NULL) {
        sulfur_graphics_presentation_information content_info;
        status = sulfur_graphics_target_get_presentation_information(native->graphics_content_target, &content_info);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_target_set_presentation_preference(native->graphics_content_target, preference);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_graphics_target_set_presentation_preference(native->graphics_target, frame_info.requested);
            return status;
        }
        if (changed) {
            native->decoration_rendered = false;
        }
        changed |= content_info.requested != preference;
    }
    return changed ? publish_window_event(window, SULFUR_WINDOW_CONFIGURED) : SULFUR_STATUS_SUCCESS;
}

static void window_release(sulfur_window *window)
{
    if (window != NULL && atomic_fetch_sub(&window->references, 1U) == 1U) {
        free(window);
    }
}

static sulfur_status window_event_copy(void *destination, const void *source, void *user)
{
    (void)user;
    const sulfur_window_event *event = source;
    if (event->window != NULL) {
        (void)atomic_fetch_add(&event->window->references, 1U);
    }
    *(sulfur_window_event *)destination = *event;
    return SULFUR_STATUS_SUCCESS;
}

static void window_event_release(void *payload, void *user)
{
    (void)user;
    const sulfur_window_event *event = payload;
    window_release(event->window);
}

const sulfur_event_type sulfur_window_event_type = {
    .size = sizeof(sulfur_window_event),
    .copy = window_event_copy,
    .destroy = window_event_release,
};

sulfur_status sulfur_window_context_create(sulfur_window_context **context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *context = NULL;
    sulfur_window_context *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_window_wayland_context_init(created);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    *context = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_context_destroy_checked(sulfur_window_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status first = SULFUR_STATUS_SUCCESS;
    if (context->event_loop != NULL) {
        first = sulfur_window_detach_event_loop(context);
        if (first != SULFUR_STATUS_SUCCESS) {
            return first;
        }
    }
    while (context->window_count != 0U) {
        size_t count = context->window_count;
        sulfur_status status = sulfur_window_destroy_checked(context->windows[count - 1U]);
        if (first == SULFUR_STATUS_SUCCESS) {
            first = status;
        }
        if (context->window_count == count) {
            return first;
        }
    }
    sulfur_status status = sulfur_window_wayland_context_destroy(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        return first == SULFUR_STATUS_SUCCESS ? status : first;
    }
    free(context->windows);
    free(context);
    return first;
}

void sulfur_window_context_destroy(sulfur_window_context *context)
{
    sulfur_status status = sulfur_window_context_destroy_checked(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Sulfur window context cleanup failed: %s\n", sulfur_status_string(status));
    }
}

static sulfur_status context_add_window(sulfur_window_context *context, sulfur_window *window)
{
    if (context->window_count == context->window_capacity) {
        size_t capacity = context->window_capacity == 0U ? 4U : context->window_capacity * 2U;
        if (capacity < context->window_capacity || capacity > SIZE_MAX / sizeof(*context->windows)) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        sulfur_window **replacement = realloc(context->windows,
                                              capacity * sizeof(*replacement));
        if (replacement == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        context->windows = replacement;
        context->window_capacity = capacity;
    }
    context->windows[context->window_count++] = window;
    return SULFUR_STATUS_SUCCESS;
}

static void context_remove_window(sulfur_window_context *context, sulfur_window *window)
{
    for (size_t i = 0U; i < context->window_count; ++i) {
        if (context->windows[i] == window) {
            for (size_t j = i + 1U; j < context->window_count; ++j) {
                context->windows[j - 1U] = context->windows[j];
            }
            --context->window_count;
            return;
        }
    }
}

sulfur_status sulfur_window_create(sulfur_window_context *context,
                                   const sulfur_window_configuration *config,
                                   sulfur_window **window)
{
    if (context == NULL || window == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *window = NULL;
    if (context->next_window_id == UINT64_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_window_configuration effective;
    sulfur_status status = sulfur_window_config_resolve(config, &effective);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }

    sulfur_window *created = calloc(1U, sizeof(*created));
    sulfur_pane **panes = calloc(1U, sizeof(*panes));
    if (created == NULL || panes == NULL) {
        free(created);
        free(panes);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->context = context;
    created->pane_target = wayland_pane_window_target;
    created->pane_cursor = wayland_pane_cursor;
    atomic_init(&created->references, 1U);
    created->confirmed.id = ++context->next_window_id;
    created->confirmed.title[0] = '\0';
    if (effective.title != NULL) {
        (void)snprintf(created->confirmed.title, sizeof(created->confirmed.title), "%s", effective.title);
    }
    created->confirmed.width = effective.width;
    created->confirmed.height = effective.height;
    created->confirmed.min_width = effective.min_width;
    created->confirmed.min_height = effective.min_height;
    created->confirmed.max_width = effective.max_width;
    created->confirmed.max_height = effective.max_height;
    created->confirmed.resizable = effective.resizable;
    created->confirmed.visible = false;
    created->confirmed.fullscreen = effective.fullscreen;
    created->confirmed.maximized = effective.maximized;
    created->confirmed.decorated = false;
    created->confirmed.logical_width = effective.width;
    created->confirmed.logical_height = effective.height;
    created->confirmed.framebuffer_width = effective.width;
    created->confirmed.framebuffer_height = effective.height;
    created->confirmed.display_scale = 1.0;
    created->requested = created->confirmed;
    created->requested.visible = effective.visible;
    created->requested.decorated = effective.decorated;
    created->requested.decoration_mode = effective.decoration_mode;

    sulfur_pane *default_pane = calloc(1U, sizeof(*default_pane));
    if (default_pane == NULL) {
        free(panes);
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *default_pane = (sulfur_pane){
        .id = sulfur_pane_allocate_id(),
        .window = created,
        .bounds = {.width = effective.width, .height = effective.height},
        .stacking_order = 0,
        .visible = true,
    };
    panes[0] = default_pane;
    created->panes = panes;
    created->pane_capacity = 1U;
    created->pane_count = 1U;
    created->default_pane = default_pane;
    status = context_add_window(context, created);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(default_pane);
        free(panes);
        free(created);
        return status;
    }
    status = sulfur_window_wayland_create(created, &effective);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_window_destroy(created);
        return status;
    }
    *window = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_destroy_checked(sulfur_window *window)
{
    if (window == NULL || window->context == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    window->confirmed.close_requested = true;
    window->requested.close_requested = true;
    sulfur_window_wayland_stop(window);
    for (size_t i = 0U; i < window->pane_count; ++i) {
        (void)sulfur_pane_invalidate(window->panes[i]);
    }
    sulfur_status first = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < window->pane_count; ++i) {
        sulfur_status status = sulfur_window_pane_release_buffer(window->panes[i]);
        if (first == SULFUR_STATUS_SUCCESS) {
            first = status;
        }
        if (window->panes[i]->buffer_target != NULL || window->panes[i]->buffer_quad != NULL) {
            return first;
        }
    }
    sulfur_status status = sulfur_window_wayland_destroy(window);
    if (first == SULFUR_STATUS_SUCCESS) {
        first = status;
    }
    if (window->native != NULL) {
        return first;
    }
    context_remove_window(window->context, window);
    for (size_t i = 0U; i < window->pane_count; ++i) {
        sulfur_pane_layout_destroy(window->panes[i]);
        free(window->panes[i]);
    }
    free(window->panes);
    window->panes = NULL;
    window->pane_count = 0U;
    window->default_pane = NULL;
    window->context = NULL;
    window_release(window);
    return first;
}

void sulfur_window_destroy(sulfur_window *window)
{
    sulfur_status status = sulfur_window_destroy_checked(window);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Sulfur window cleanup failed: %s\n", sulfur_status_string(status));
    }
}

sulfur_status sulfur_window_set_title(sulfur_window *window, const char *title)
{
    if (window == NULL || title == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (strlen(title) >= sizeof(window->requested.title)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    (void)snprintf(window->requested.title, sizeof(window->requested.title), "%s", title);
    sulfur_status status = sulfur_window_wayland_set_title(window);
    if (status == SULFUR_STATUS_SUCCESS) {
        (void)snprintf(window->confirmed.title, sizeof(window->confirmed.title), "%s", title);
    }
    return status;
}

sulfur_status sulfur_window_set_resizable(sulfur_window *window, bool resizable)
{
    if (window == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    window->requested.resizable = resizable;
    sulfur_status status = sulfur_window_wayland_set_resizable(window);
    if (status == SULFUR_STATUS_SUCCESS) {
        window->confirmed.resizable = resizable;
    }
    return status;
}

sulfur_status sulfur_window_request_size(sulfur_window *window, uint32_t width, uint32_t height)
{
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    const sulfur_window_information *requested = &window->requested;
    struct sulfur_wayland_window *native = window->native;
    uint32_t border = native->content_surface != NULL ? DECORATION_BORDER : 0U;
    uint32_t title = native->content_surface != NULL ? DECORATION_TITLE : 0U;
    if (width == 0U || height == 0U || width > INT32_MAX - 2U * border ||
        height > INT32_MAX - title - border ||
        width < requested->min_width || height < requested->min_height ||
        (requested->max_width != 0U && width > requested->max_width) ||
        (requested->max_height != 0U && height > requested->max_height)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_graphics_target *target = wayland_pane_window_target(window->default_pane);
    if (sulfur_graphics_target_has_active_frame(target)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (native->floating) {
        if (native->libdecor_frame != NULL) {
            struct sulfur_wayland_context *context = window->context->native;
            struct wayland_libdecor *decor = &context->libdecor;
            struct libdecor_state *state = decor->state_new((int)width, (int)height);
            if (state == NULL) {
                return SULFUR_STATUS_ALLOCATION_FAILED;
            }
            native->libdecor_waiting_for_content = true;
            sulfur_window_configure(window, width, height, false, false);
            set_size_limits(window);
            decor->frame_commit(native->libdecor_frame, state, NULL);
            decor->state_free(state);
            if (decor->failed) {
                return SULFUR_STATUS_INITIALIZATION_FAILED;
            }
        } else {
            status = set_xdg_geometry(window, width, height, false, false);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            native->application_size = true;
            set_size_limits(window);
        }
        native->floating_width = width;
        native->floating_height = height;
    }
    window->requested.width = window->requested.logical_width = width;
    window->requested.height = window->requested.logical_height = height;
    window->requested.framebuffer_width = width;
    window->requested.framebuffer_height = height;
    native->size_pending = !native->floating;
    if (native->size_pending) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (window->confirmed.visible && !native->custom_content) {
        status = sulfur_window_wayland_present_solid(window, native->red, native->green, native->blue);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    status = publish_window_event(window, SULFUR_WINDOW_CONFIGURED);
    return status == SULFUR_STATUS_SUCCESS ? flush_window(window) : status;
}

sulfur_status sulfur_window_set_size_limits(sulfur_window *window,
                                             uint32_t min_width, uint32_t min_height,
                                             uint32_t max_width, uint32_t max_height)
{
    if (window == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (min_width > INT32_MAX || min_height > INT32_MAX ||
        max_width > INT32_MAX || max_height > INT32_MAX ||
        (max_width != 0U && min_width > max_width) ||
        (max_height != 0U && min_height > max_height)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    window->requested.min_width = min_width;
    window->requested.min_height = min_height;
    window->requested.max_width = max_width;
    window->requested.max_height = max_height;
    sulfur_status status = sulfur_window_wayland_set_resizable(window);
    if (status == SULFUR_STATUS_SUCCESS) {
        window->confirmed.min_width = min_width;
        window->confirmed.min_height = min_height;
        window->confirmed.max_width = max_width;
        window->confirmed.max_height = max_height;
    }
    return status;
}

sulfur_status sulfur_window_set_visible(sulfur_window *window, bool visible)
{
    if (window == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!visible) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (window->confirmed.visible) {
        window->requested.visible = true;
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_window_wayland_present_solid(window, 32U, 32U, 32U);
    if (status == SULFUR_STATUS_SUCCESS) {
        window->requested.visible = true;
    }
    return status;
}

sulfur_status sulfur_window_set_fullscreen(sulfur_window *window, bool fullscreen)
{
    if (window == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    window->requested.fullscreen = fullscreen;
    return sulfur_window_wayland_set_fullscreen(window);
}

sulfur_status sulfur_window_set_fullscreen_display(sulfur_window *window, uint64_t display_id)
{
    if (window == NULL || window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    struct sulfur_wayland_context *context = window->context->native;
    if (display_id != 0U && find_output(context, display_id) == NULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct sulfur_wayland_window *native = window->native;
    native->fullscreen_display = display_id;
    if (window->requested.fullscreen) {
        return sulfur_window_wayland_set_fullscreen(window);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_set_maximized(sulfur_window *window, bool maximized)
{
    if (window == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    window->requested.maximized = maximized;
    return sulfur_window_wayland_set_maximized(window);
}

sulfur_status sulfur_window_request_minimize(sulfur_window *window)
{
    if (window == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_window_wayland_minimize(window);
}

sulfur_status sulfur_window_request_restore(sulfur_window *window)
{
    return window == NULL ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_window_request_close(sulfur_window *window)
{
    if (window == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_SUCCESS;
    }
    window->confirmed.close_requested = true;
    window->requested.close_requested = true;
    sulfur_window_wayland_stop(window);
    return sulfur_window_wayland_close_event(window);
}

sulfur_status sulfur_window_poll_events(sulfur_window_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return context->event_loop == NULL ? sulfur_window_wayland_poll(context)
        : SULFUR_STATUS_RESOURCE_BUSY;
}

sulfur_status sulfur_window_wait_events(sulfur_window_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return context->event_loop == NULL ? sulfur_window_wayland_wait(context)
        : SULFUR_STATUS_RESOURCE_BUSY;
}

sulfur_status sulfur_window_attach_event_loop(sulfur_window_context *context,
                                               sulfur_event_loop *loop)
{
    if (context == NULL || loop == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->event_loop != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_event_context *events = NULL;
    sulfur_status status = sulfur_event_loop_get_events(loop, &events);
    sulfur_event_source source = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_window_wayland_attach_event_loop(context, loop, &source);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        context->events = events;
        context->event_loop = loop;
        context->event_source = source;
    }
    return status;
}

sulfur_status sulfur_window_detach_event_loop(sulfur_window_context *context)
{
    if (context == NULL || context->event_loop == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->input != NULL) {
        sulfur_status status = sulfur_window_detach_input(context);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_status status = sulfur_window_wayland_detach_event_loop(context);
    if (status == SULFUR_STATUS_SUCCESS) {
        context->events = NULL;
        context->event_loop = NULL;
        context->event_source = 0U;
    }
    return status;
}

sulfur_status sulfur_window_attach_input(sulfur_window_context *context,
                                         sulfur_input_context *input)
{
    if (context == NULL || context->event_loop == NULL || input == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->input != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = sulfur_input_backend_initialize(input, SULFUR_INPUT_BACKEND_WAYLAND);
    if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_RESOURCE_BUSY) {
        return status;
    }
    status = sulfur_input_attach_event_loop(input, context->event_loop);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    context->input = input;
    status = sulfur_window_wayland_attach_input(context);
    if (status != SULFUR_STATUS_SUCCESS) {
        (void)sulfur_window_detach_input(context);
    }
    return status;
}

sulfur_status sulfur_window_detach_input(sulfur_window_context *context)
{
    if (context == NULL || context->input == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_window_wayland_detach_input(context);
    sulfur_status status = sulfur_input_detach_event_loop(context->input);
    context->input = NULL;
    return status;
}
