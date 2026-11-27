#include "window/window_internal.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void window_remove_pane(sulfur_window *window, sulfur_pane *pane)
{
    if (window == NULL || pane == NULL) {
        return;
    }
    for (size_t i = 0U; i < window->pane_count; ++i) {
        if (window->panes[i] == pane) {
            for (size_t j = i + 1U; j < window->pane_count; ++j) {
                window->panes[j - 1U] = window->panes[j];
            }
            --window->pane_count;
            window->panes[window->pane_count] = NULL;
            free(pane);
            if (window->default_pane == pane) {
                window->default_pane = NULL;
            }
            break;
        }
    }
}

void sulfur_window_config_default(sulfur_window_config *config)
{
    if (config == NULL) {
        return;
    }
    *config = (sulfur_window_config){
        .title = "Sulfur",
        .width = 1280U,
        .height = 720U,
        .min_width = 0U,
        .min_height = 0U,
        .max_width = 0U,
        .max_height = 0U,
        .resizable = true,
        .visible = true,
        .fullscreen = false,
        .maximized = false,
        .decorated = true,
    };
}

sulfur_status sulfur_window_config_resolve(const sulfur_window_config *config,
                                           sulfur_window_config *effective)
{
    if (effective == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_window_config_default(effective);
    if (config != NULL) {
        *effective = *config;
        if (effective->title == NULL) {
            effective->title = "Sulfur";
        }
    }
    if (effective->width == 0U || effective->height == 0U ||
        effective->width > INT32_MAX || effective->height > INT32_MAX ||
        effective->min_width > INT32_MAX || effective->min_height > INT32_MAX ||
        effective->max_width > INT32_MAX || effective->max_height > INT32_MAX ||
        (effective->max_width != 0U && effective->min_width > effective->max_width) ||
        (effective->max_height != 0U && effective->min_height > effective->max_height) ||
        (effective->max_width != 0U && effective->width > effective->max_width) ||
        (effective->max_height != 0U && effective->height > effective->max_height) ||
        effective->width < effective->min_width || effective->height < effective->min_height ||
        strlen(effective->title) >= sizeof(((sulfur_window_info *)0)->title)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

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

void sulfur_window_context_destroy(sulfur_window_context *context)
{
    if (context == NULL) {
        return;
    }
    while (context->window_count != 0U) {
        sulfur_window_destroy(context->windows[context->window_count - 1U]);
    }
    sulfur_window_wayland_context_destroy(context);
    free(context->windows);
    free(context);
}

void sulfur_window_configure(sulfur_window *window, uint32_t width,
                             uint32_t height, bool fullscreen, bool maximized)
{
    if (width != 0U) {
        window->confirmed.width = width;
        window->confirmed.logical_width = width;
    }
    if (height != 0U) {
        window->confirmed.height = height;
        window->confirmed.logical_height = height;
    }
    window->confirmed.fullscreen = fullscreen;
    window->confirmed.maximized = maximized;
    uint32_t scale = (uint32_t)window->confirmed.display_scale;
    uint64_t framebuffer_width = (uint64_t)window->confirmed.width * scale;
    uint64_t framebuffer_height = (uint64_t)window->confirmed.height * scale;
    window->confirmed.framebuffer_width = framebuffer_width > UINT32_MAX
        ? UINT32_MAX : (uint32_t)framebuffer_width;
    window->confirmed.framebuffer_height = framebuffer_height > UINT32_MAX
        ? UINT32_MAX : (uint32_t)framebuffer_height;
    window->default_pane->bounds.width = window->confirmed.logical_width;
    window->default_pane->bounds.height = window->confirmed.logical_height;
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
                                   const sulfur_window_config *config,
                                   sulfur_window **window)
{
    if (context == NULL || window == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *window = NULL;
    sulfur_window_config effective;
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

    sulfur_pane *default_pane = calloc(1U, sizeof(*default_pane));
    if (default_pane == NULL) {
        free(panes);
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *default_pane = (sulfur_pane){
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
    status = sulfur_window_wayland_create(created, &effective);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_window_wayland_destroy(created);
        free(default_pane);
        free(panes);
        free(created);
        return status;
    }
    status = context_add_window(context, created);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_window_wayland_destroy(created);
        free(default_pane);
        free(panes);
        free(created);
        return status;
    }
    *window = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_window_destroy(sulfur_window *window)
{
    if (window == NULL) {
        return;
    }
    context_remove_window(window->context, window);
    sulfur_window_wayland_destroy(window);
    for (size_t i = 0U; i < window->pane_count; ++i) {
        free(window->panes[i]);
    }
    free(window->panes);
    free(window);
}

sulfur_status sulfur_window_get_info(const sulfur_window *window,
                                     sulfur_window_info *info)
{
    if (window == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = window->confirmed;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_get_requested_info(const sulfur_window *window,
                                               sulfur_window_info *info)
{
    if (window == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = window->requested;
    return SULFUR_STATUS_SUCCESS;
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
    window->confirmed.close_requested = true;
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_window_should_close(const sulfur_window *window)
{
    return window != NULL && window->confirmed.close_requested;
}

sulfur_status sulfur_window_get_default_pane(sulfur_window *window,
                                             sulfur_pane **pane)
{
    if (window == NULL || pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pane = window->default_pane;
    return window->default_pane != NULL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_pane_create(sulfur_window *window,
                                  const sulfur_pane_config *config,
                                  sulfur_pane **pane)
{
    if (window == NULL || pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pane = NULL;
    if (window->pane_count == window->pane_capacity) {
        size_t capacity = window->pane_capacity == 0U ? 4U : window->pane_capacity * 2U;
        if (capacity < window->pane_capacity || capacity > SIZE_MAX / sizeof(*window->panes)) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        sulfur_pane **replacement = realloc(window->panes,
                                           capacity * sizeof(*replacement));
        if (replacement == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        window->panes = replacement;
        window->pane_capacity = capacity;
    }
    int32_t order = config != NULL ? config->stacking_order : 0;
    if (config == NULL) {
        for (size_t i = 0U; i < window->pane_count; ++i) {
            if (window->panes[i]->stacking_order >= order) {
                if (window->panes[i]->stacking_order == INT32_MAX) {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
                order = window->panes[i]->stacking_order + 1;
            }
        }
    }
    sulfur_pane *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *created = (sulfur_pane){
        .window = window,
        .bounds = config != NULL ? config->bounds : (sulfur_window_rect){
            .width = window->confirmed.logical_width,
            .height = window->confirmed.logical_height,
        },
        .stacking_order = order,
        .visible = config != NULL ? config->visible : true,
    };
    window->panes[window->pane_count++] = created;
    *pane = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_pane_destroy(sulfur_pane *pane)
{
    if (pane == NULL || pane->window == NULL || pane == pane->window->default_pane) {
        return;
    }
    window_remove_pane(pane->window, pane);
}

sulfur_window *sulfur_pane_get_window(const sulfur_pane *pane)
{
    return pane != NULL ? pane->window : NULL;
}

sulfur_status sulfur_pane_get_info(const sulfur_pane *pane,
                                    sulfur_pane_info *info)
{
    if (pane == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = (sulfur_pane_info){
        .bounds = pane->bounds,
        .stacking_order = pane->stacking_order,
        .visible = pane->visible,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_set_bounds(sulfur_pane *pane,
                                      const sulfur_window_rect *bounds)
{
    if (pane == NULL || bounds == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    pane->bounds = *bounds;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_set_stacking_order(sulfur_pane *pane,
                                              int32_t stacking_order)
{
    if (pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    pane->stacking_order = stacking_order;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_set_visible(sulfur_pane *pane, bool visible)
{
    if (pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    pane->visible = visible;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_poll_events(sulfur_window_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_window_wayland_poll(context);
}

sulfur_status sulfur_window_wait_events(sulfur_window_context *context)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_window_wayland_wait(context);
}
