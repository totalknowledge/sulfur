#include "window/window_internal.h"
#include <sulfur/graphics.h>
#include <sulfur/input.h>
#include "graphics/graphics_internal.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

sulfur_status sulfur_window_pane_release_buffer(sulfur_pane *pane)
{
    if (pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pane->buffer_target != NULL &&
        (pane->buffer_target->frame_active ||
         (pane->buffer_target->offscreen_texture != NULL &&
          pane->buffer_target->offscreen_texture->frame_references != 0U))) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    (void)sulfur_pane_invalidate(pane);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (pane->buffer_quad != NULL) {
        status = sulfur_graphics_geometry_destroy(pane->buffer_quad);
        if (status == SULFUR_STATUS_DEVICE_LOST) {
            sulfur_graphics_geometry_release_idle(pane->buffer_quad);
        } else if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        pane->buffer_quad = NULL;
    }
    if (pane->buffer_target != NULL) {
        sulfur_graphics_context *graphics = pane->buffer_target->context;
        sulfur_status cleanup = sulfur_graphics_target_destroy_checked(&pane->buffer_target);
        if (pane->buffer_target != NULL) {
            return status == SULFUR_STATUS_SUCCESS ? cleanup : status;
        }
        graphics->retained_pane_bytes -= pane->retained_bytes;
        pane->retained_bytes = 0U;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = cleanup;
        }
    }
    return status;
}

bool sulfur_window_pane_prefers_buffer(const sulfur_pane *pane, float preference,
                                       uint64_t estimated_bytes, uint64_t budget_bytes,
                                       uint64_t other_bytes)
{
    if (pane == NULL || !pane->visible || preference <= 0.0f ||
        budget_bytes == 0U || estimated_bytes > budget_bytes ||
        other_bytes > budget_bytes - estimated_bytes) {
        return false;
    }
    if (preference >= 1.0f) {
        return true;
    }
    float cost = fminf((float)pane->last_content_cost / 200.0f, 1.0f);
    float pressure = (float)(other_bytes + estimated_bytes) / (float)budget_bytes;
    float score = preference + 0.30f * pane->reuse_tendency +
                  0.24f * cost * (0.25f + 0.75f * pane->reuse_tendency) -
                  0.25f * pressure;
    return score >= (pane->policy_buffered ? 0.60f : 0.65f);
}

static void window_remove_pane(sulfur_window *window, sulfur_pane *pane)
{
    if (window == NULL || pane == NULL) {
        return;
    }
    for (size_t i = 0U; i < window->pane_count; ++i) {
        if (window->panes[i] == pane) {
            sulfur_status status = sulfur_window_pane_release_buffer(pane);
            if (status != SULFUR_STATUS_SUCCESS) {
                fprintf(stderr, "Sulfur pane cleanup failed: %s\n", sulfur_status_string(status));
                if (pane->buffer_target != NULL || pane->buffer_quad != NULL) {
                    return;
                }
            }
            for (size_t j = i + 1U; j < window->pane_count; ++j) {
                window->panes[j - 1U] = window->panes[j];
            }
            --window->pane_count;
            window->panes[window->pane_count] = NULL;
            if (window->default_pane == pane) {
                window->default_pane = NULL;
            }
            free(pane);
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
    if (window->default_pane->bounds.width != window->confirmed.logical_width ||
        window->default_pane->bounds.height != window->confirmed.logical_height) {
        (void)sulfur_pane_invalidate(window->default_pane);
    }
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
    if (context->next_window_id == UINT64_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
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

sulfur_status sulfur_window_get_info(const sulfur_window *window,
                                     sulfur_window_info *info)
{
    if (window == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = window->confirmed;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_window_get_render_stats(const sulfur_window *window,
                                              sulfur_window_render_stats *stats)
{
    if (window == NULL || stats == NULL || window->pane_count > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *stats = (sulfur_window_render_stats){0};
    for (size_t i = 0U; i < window->pane_count; ++i) {
        const sulfur_pane *pane = window->panes[i];
        if (pane->visible) {
            if (pane->buffered || pane->policy_buffered) {
                ++stats->buffered_panes;
            } else {
                ++stats->direct_panes;
            }
        }
        stats->cache_hits += pane->reuse_count;
        stats->pane_redraws += pane->render_count;
        stats->retained_gpu_bytes += pane->retained_bytes;
    }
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
    if (window->confirmed.close_requested) {
        return SULFUR_STATUS_SUCCESS;
    }
    window->confirmed.close_requested = true;
    window->requested.close_requested = true;
    sulfur_window_wayland_stop(window);
    return sulfur_window_wayland_close_event(window);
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
        .buffered = config != NULL ? config->buffered : false,
    };
    window->panes[window->pane_count++] = created;
    *pane = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_create_virtual(sulfur_graphics_context *graphics,
                                         uint32_t width, uint32_t height,
                                         sulfur_pane **pane)
{
    if (graphics == NULL || pane == NULL || width == 0U || height == 0U ||
        width > INT32_MAX || height > INT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pane = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_status status = sulfur_graphics_offscreen_target_create(graphics, width, height,
                                                                   &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_pane *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        sulfur_graphics_target_destroy(target);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *created = (sulfur_pane){
        .virtual_target = target,
        .bounds = {.x = 0, .y = 0, .width = width, .height = height},
        .stacking_order = 0,
        .visible = true,
    };
    *pane = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_pane_destroy(sulfur_pane *pane)
{
    if (pane == NULL) {
        return;
    }
    if (pane->virtual_target != NULL) {
        sulfur_graphics_target_cancel_frame(pane->virtual_target);
        sulfur_status status = sulfur_graphics_target_destroy_checked(&pane->virtual_target);
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "Sulfur virtual pane cleanup failed: %s\n", sulfur_status_string(status));
        }
        if (pane->virtual_target == NULL) {
            free(pane);
        }
        return;
    }
    if (pane->window == NULL || pane == pane->window->default_pane) {
        return;
    }
    if (pane->buffer_target != NULL && pane->buffer_target->frame_active) {
        sulfur_graphics_target_cancel_frame(pane->buffer_target);
    }
    if (pane->buffer_target != NULL && pane->buffer_target->offscreen_texture != NULL &&
        pane->buffer_target->offscreen_texture->frame_references != 0U) {
        pane->destroy_pending = true;
        pane->visible = false;
        return;
    }
    (void)sulfur_pane_frame_end(pane);
    window_remove_pane(pane->window, pane);
}

sulfur_window *sulfur_pane_get_window(const sulfur_pane *pane)
{
    return pane != NULL ? pane->window : NULL;
}

sulfur_status sulfur_pane_get_texture(sulfur_pane *pane,
                                      sulfur_graphics_texture **borrowed_texture)
{
    if (pane == NULL || borrowed_texture == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *borrowed_texture = NULL;
    if (pane->virtual_target == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return sulfur_graphics_target_get_texture(pane->virtual_target, borrowed_texture);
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
        .buffered = pane->buffered || pane->policy_buffered,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_invalidate(sulfur_pane *pane)
{
    if (pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_unwatch_textures(&pane->watchers);
    sulfur_graphics_pane_cache_destroy(pane->direct_cache);
    pane->direct_cache = NULL;
    pane->cache_valid = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_get_render_stats(const sulfur_pane *pane,
                                           sulfur_pane_render_stats *stats)
{
    if (pane == NULL || stats == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *stats = (sulfur_pane_render_stats){
        .render_count = pane->render_count,
        .reuse_count = pane->reuse_count,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_set_retention_override(sulfur_pane *pane,
                                                 float preference)
{
    if (pane == NULL || !isfinite(preference) ||
        preference < 0.0f || preference > 1.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pane->virtual_target != NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    pane->retention_override = preference;
    pane->retention_override_set = true;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_clear_retention_override(sulfur_pane *pane)
{
    if (pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pane->virtual_target != NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    pane->retention_override_set = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_set_size(sulfur_pane *pane,
                                   uint32_t width, uint32_t height)
{
    if (pane == NULL || width == 0U || height == 0U ||
        width > INT32_MAX || height > INT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pane->virtual_target != NULL) {
        sulfur_status status = sulfur_graphics_target_resize(pane->virtual_target,
                                                             width, height);
        if (status == SULFUR_STATUS_SUCCESS) {
            pane->bounds.width = width;
            pane->bounds.height = height;
        }
        return status;
    }
    pane->bounds.width = width;
    pane->bounds.height = height;
    (void)sulfur_pane_invalidate(pane);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_set_bounds(sulfur_pane *pane,
                                      const sulfur_window_rect *bounds)
{
    if (pane == NULL || bounds == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pane->virtual_target != NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (pane->bounds.width != bounds->width || pane->bounds.height != bounds->height) {
        (void)sulfur_pane_invalidate(pane);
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
    if (pane->virtual_target != NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    pane->stacking_order = stacking_order;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_set_visible(sulfur_pane *pane, bool visible)
{
    if (pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pane->virtual_target != NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    pane->visible = visible;
    return SULFUR_STATUS_SUCCESS;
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
    sulfur_status status = sulfur_event_loop_remove_source(context->event_loop,
                                                            context->event_source);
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
