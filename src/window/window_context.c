#include "window/window_internal.h"
#include "graphics/graphics_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

sulfur_status sulfur_window_publish_event(sulfur_window *window,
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
    sulfur_status status = sulfur_window_backend_context_init(created);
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
    sulfur_status status = sulfur_window_backend_context_destroy(context);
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
    created->confirmed.fullscreen_mode = effective.fullscreen
        ? SULFUR_WINDOW_FULLSCREEN_BORDERLESS
        : SULFUR_WINDOW_FULLSCREEN_WINDOWED;
    created->confirmed.exclusive_fullscreen_supported = false;
    created->confirmed.exclusive_fullscreen_fallback =
        effective.fullscreen_mode == SULFUR_WINDOW_FULLSCREEN_EXCLUSIVE;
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
    created->requested.fullscreen_mode = effective.fullscreen_mode;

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
    status = sulfur_window_backend_create(created, &effective);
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
    sulfur_window_backend_stop(window);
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
    sulfur_status status = sulfur_window_backend_destroy(window);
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
    sulfur_status status = sulfur_window_backend_set_title(window);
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
    sulfur_status status = sulfur_window_backend_set_resizable(window);
    if (status == SULFUR_STATUS_SUCCESS) {
        window->confirmed.resizable = resizable;
    }
    return status;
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
    sulfur_status status = sulfur_window_backend_set_resizable(window);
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
    sulfur_status status = sulfur_window_backend_set_visible(window, visible);
    if (status == SULFUR_STATUS_SUCCESS) {
        window->requested.visible = visible;
    }
    return status;
}

sulfur_status sulfur_window_set_fullscreen_mode(sulfur_window *window,
                                                sulfur_window_fullscreen_mode mode)
{
    if (window == NULL ||
        mode < SULFUR_WINDOW_FULLSCREEN_WINDOWED ||
        mode > SULFUR_WINDOW_FULLSCREEN_EXCLUSIVE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool fullscreen = mode != SULFUR_WINDOW_FULLSCREEN_WINDOWED;
    window->requested.fullscreen = fullscreen;
    window->requested.fullscreen_mode = mode;
    window->requested.exclusive_fullscreen_fallback =
        mode == SULFUR_WINDOW_FULLSCREEN_EXCLUSIVE &&
        !window->requested.exclusive_fullscreen_supported;
    return sulfur_window_backend_set_fullscreen(window);
}

sulfur_status sulfur_window_set_fullscreen(sulfur_window *window, bool fullscreen)
{
    return sulfur_window_set_fullscreen_mode(
        window,
        fullscreen ? SULFUR_WINDOW_FULLSCREEN_BORDERLESS : SULFUR_WINDOW_FULLSCREEN_WINDOWED);
}

sulfur_status sulfur_window_set_maximized(sulfur_window *window, bool maximized)
{
    if (window == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    window->requested.maximized = maximized;
    return sulfur_window_backend_set_maximized(window);
}

sulfur_status sulfur_window_request_minimize(sulfur_window *window)
{
    if (window == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_window_backend_minimize(window);
}

sulfur_status sulfur_window_request_restore(sulfur_window *window)
{
    return window == NULL ? SULFUR_STATUS_INVALID_ARGUMENT : sulfur_window_backend_restore(window);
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
    sulfur_window_backend_stop(window);
    return sulfur_window_publish_event(window, SULFUR_WINDOW_CLOSE_REQUESTED);
}

sulfur_status sulfur_window_poll_events(sulfur_window_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return context->event_loop == NULL ? sulfur_window_backend_poll(context)
        : SULFUR_STATUS_RESOURCE_BUSY;
}

sulfur_status sulfur_window_wait_events(sulfur_window_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return context->event_loop == NULL ? sulfur_window_backend_wait(context)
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
        status = sulfur_window_backend_attach_event_loop(context, loop, &source);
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
    sulfur_status status = sulfur_window_backend_detach_event_loop(context);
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
    sulfur_status status = sulfur_input_backend_initialize(input, sulfur_window_input_backend);
    if (status != SULFUR_STATUS_SUCCESS && status != SULFUR_STATUS_RESOURCE_BUSY) {
        return status;
    }
    status = sulfur_input_attach_event_loop(input, context->event_loop);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    context->input = input;
    status = sulfur_window_backend_attach_input(context);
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
    sulfur_window_backend_detach_input(context);
    sulfur_status status = sulfur_input_detach_event_loop(context->input);
    context->input = NULL;
    return status;
}

sulfur_status sulfur_window_begin_content(sulfur_window *window, sulfur_graphics_target *content)
{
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
    }
    return status;
}

void sulfur_window_reap_panes(sulfur_window *window)
{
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
}

sulfur_status sulfur_window_frame_end(sulfur_window *window)
{
    bool presented;
    return sulfur_window_frame_present(window, &presented);
}
