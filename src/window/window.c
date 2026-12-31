#include "window/window_internal.h"
#include <sulfur/graphics.h>
#include <sulfur/input.h>
#include "graphics/graphics_internal.h"

#include <limits.h>
#include <math.h>
#include <float.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static _Atomic uint64_t next_pane_id = 1U;

uint64_t sulfur_pane_allocate_id(void)
{
    return atomic_fetch_add(&next_pane_id, 1U);
}

void sulfur_window_pane_cursor(sulfur_pane *pane, bool horizontal, bool active)
{
    if (pane != NULL && pane->window != NULL && pane->window->pane_cursor != NULL) {
        pane->window->pane_cursor(pane, horizontal, active);
    }
}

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

static void set_layout_bounds(sulfur_pane *pane, sulfur_layout_rect bounds);

/* Advances whenever a UI context becomes clean, so repeated changes to a tree whose contexts are
   all still dirty return at the root instead of walking the tree again. */
static _Atomic uint64_t pane_change_epoch = 1U;

void sulfur_pane_changes_observed(void)
{
    atomic_fetch_add_explicit(&pane_change_epoch, 1U, memory_order_relaxed);
}

static sulfur_pane *pane_root(sulfur_pane *pane)
{
    while (pane->parent != NULL) {
        pane = pane->parent;
    }
    return pane;
}

static void report_changed(sulfur_pane *pane, bool notify)
{
    for (sulfur_pane_lifetime *watch = pane->lifetime, *next; watch != NULL; watch = next) {
        next = watch->next;
        if (watch->changed != NULL) {
            watch->changed(watch->user, notify);
        }
    }
    if (pane->decoration_ops != NULL && pane->decoration_ops->changed != NULL) {
        pane->decoration_ops->changed(pane->decoration, notify);
    }
    for (size_t i = 0U; i < pane->child_count; ++i) {
        const sulfur_pane_layout_child *child = &pane->children[i];
        if (child->child.pane != NULL) {
            report_changed(child->child.pane, notify);
        } else if (child->ops->changed != NULL) {
            child->ops->changed(child->child.control, notify);
        }
    }
}

bool sulfur_pane_mark_changed(sulfur_pane *pane)
{
    sulfur_pane *root = pane_root(pane);
    uint64_t epoch = atomic_load_explicit(&pane_change_epoch, memory_order_relaxed);
    if (root->change_epoch == epoch) {
        return false;
    }
    root->change_epoch = epoch;
    report_changed(root, false);
    return true;
}

void sulfur_pane_notify_changed(sulfur_pane *pane)
{
    report_changed(pane_root(pane), true);
}

static void pane_changed(sulfur_pane *pane)
{
    if (sulfur_pane_mark_changed(pane)) {
        sulfur_pane_notify_changed(pane);
    }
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
            sulfur_pane_layout_destroy(pane);
            free(pane);
            break;
        }
    }
}

void sulfur_window_configuration_default(sulfur_window_configuration *config)
{
    if (config == NULL) {
        return;
    }
    *config = (sulfur_window_configuration){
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
        .app_id = "sulfur",
        .fullscreen_mode = SULFUR_WINDOW_FULLSCREEN_WINDOWED,
    };
}

sulfur_status sulfur_window_config_resolve(const sulfur_window_configuration *config,
                                           sulfur_window_configuration *effective)
{
    if (effective == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_window_configuration_default(effective);
    if (config != NULL) {
        *effective = *config;
        if (effective->title == NULL) {
            effective->title = "Sulfur";
        }
    }
    if (effective->decoration_mode < SULFUR_WINDOW_DECORATION_AUTO ||
        effective->decoration_mode > SULFUR_WINDOW_DECORATION_NONE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (effective->decoration_mode == SULFUR_WINDOW_DECORATION_AUTO && !effective->decorated) {
        effective->decoration_mode = SULFUR_WINDOW_DECORATION_NONE;
    }
    effective->decorated = effective->decoration_mode != SULFUR_WINDOW_DECORATION_NONE;
    if (effective->fullscreen_mode < SULFUR_WINDOW_FULLSCREEN_WINDOWED ||
        effective->fullscreen_mode > SULFUR_WINDOW_FULLSCREEN_EXCLUSIVE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (effective->fullscreen_mode == SULFUR_WINDOW_FULLSCREEN_WINDOWED && effective->fullscreen) {
        effective->fullscreen_mode = SULFUR_WINDOW_FULLSCREEN_BORDERLESS;
    }
    effective->fullscreen = effective->fullscreen_mode != SULFUR_WINDOW_FULLSCREEN_WINDOWED;
    if (effective->app_id == NULL) {
        effective->app_id = "sulfur";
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
        strlen(effective->title) >= sizeof(((sulfur_window_information *)0)->title)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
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
    if (!fullscreen) {
        window->confirmed.fullscreen_mode = SULFUR_WINDOW_FULLSCREEN_WINDOWED;
        window->confirmed.exclusive_fullscreen_fallback = false;
    } else {
        window->confirmed.fullscreen_mode = SULFUR_WINDOW_FULLSCREEN_BORDERLESS;
        window->confirmed.exclusive_fullscreen_fallback =
            window->requested.fullscreen_mode == SULFUR_WINDOW_FULLSCREEN_EXCLUSIVE;
    }
    window->confirmed.maximized = maximized;
    uint32_t scale = (uint32_t)window->confirmed.display_scale;
    uint64_t framebuffer_width = (uint64_t)window->confirmed.width * scale;
    uint64_t framebuffer_height = (uint64_t)window->confirmed.height * scale;
    window->confirmed.framebuffer_width = framebuffer_width > UINT32_MAX
        ? UINT32_MAX : (uint32_t)framebuffer_width;
    window->confirmed.framebuffer_height = framebuffer_height > UINT32_MAX
        ? UINT32_MAX : (uint32_t)framebuffer_height;
    bool resized = window->default_pane->bounds.width != window->confirmed.logical_width ||
        window->default_pane->bounds.height != window->confirmed.logical_height;
    if (resized) {
        (void)sulfur_pane_invalidate(window->default_pane);
    }
    if (window->default_pane->has_layout) {
        set_layout_bounds(window->default_pane, (sulfur_layout_rect){0, 0,
            window->confirmed.logical_width, window->confirmed.logical_height});
    }
    window->default_pane->bounds.width = window->confirmed.logical_width;
    window->default_pane->bounds.height = window->confirmed.logical_height;
    if (resized) {
        pane_changed(window->default_pane);
    }
}

sulfur_status sulfur_window_get_information(const sulfur_window *window,
                                     sulfur_window_information *info)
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

sulfur_status sulfur_window_get_requested_information(const sulfur_window *window,
                                               sulfur_window_information *info)
{
    if (window == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = window->requested;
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
                                  const sulfur_pane_configuration *config,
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
        .id = sulfur_pane_allocate_id(),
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
        .id = sulfur_pane_allocate_id(),
        .virtual_target = target,
        .bounds = {.x = 0, .y = 0, .width = width, .height = height},
        .stacking_order = 0,
        .visible = true,
    };
    *pane = created;
    return SULFUR_STATUS_SUCCESS;
}

static void pane_location_changed(sulfur_pane *pane);

void sulfur_pane_destroy(sulfur_pane *pane)
{
    if (pane == NULL) {
        return;
    }
    if (pane->virtual_target != NULL) {
        (void)sulfur_pane_invalidate(pane);
        sulfur_graphics_target_cancel_frame(pane->virtual_target);
        sulfur_status status = sulfur_graphics_target_destroy_checked(&pane->virtual_target);
        if (status != SULFUR_STATUS_SUCCESS) {
            fprintf(stderr, "Sulfur virtual pane cleanup failed: %s\n", sulfur_status_string(status));
        }
        if (pane->virtual_target == NULL) {
            sulfur_pane_layout_destroy(pane);
            free(pane);
        }
        return;
    }
    if (pane->window == NULL) {
        sulfur_pane_layout_destroy(pane);
        free(pane);
        return;
    }
    if (pane == pane->window->default_pane) {
        return;
    }
    if (pane->buffer_target != NULL && pane->buffer_target->frame_active) {
        sulfur_graphics_target_cancel_frame(pane->buffer_target);
    }
    if (pane->buffer_target != NULL && pane->buffer_target->offscreen_texture != NULL &&
        pane->buffer_target->offscreen_texture->frame_references != 0U) {
        pane->destroy_pending = true;
        pane->visible = false;
        pane_location_changed(pane);
        sulfur_pane_layout_dirty(pane);
        pane_changed(pane);
        return;
    }
    (void)sulfur_pane_frame_end(pane);
    window_remove_pane(pane->window, pane);
}

uint64_t sulfur_pane_id(const sulfur_pane *pane)
{
    return pane == NULL ? 0U : pane->id;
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

sulfur_status sulfur_pane_get_information(const sulfur_pane *pane,
                                    sulfur_pane_information *info)
{
    if (pane == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_pane_resolve_layout((sulfur_pane *)pane);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    *info = (sulfur_pane_information){
        .bounds = pane->bounds,
        .stacking_order = pane->stacking_order,
        .visible = sulfur_pane_layout_visible(pane),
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
    bool resized = pane->bounds.width != width || pane->bounds.height != height;
    if (pane->virtual_target != NULL) {
        sulfur_status status = sulfur_graphics_target_resize(pane->virtual_target,
                                                             width, height);
        if (status == SULFUR_STATUS_SUCCESS) {
            if (resized) {
                (void)sulfur_pane_invalidate(pane);
            }
            pane->bounds.width = width;
            pane->bounds.height = height;
            if (pane->has_layout) {
                set_layout_bounds(pane, (sulfur_layout_rect){0, 0, width, height});
            }
            if (resized) {
                pane_changed(pane);
            }
        }
        return status;
    }
    if (pane->parent != NULL) {
        if (pane->layout.preferred_width == width && pane->layout.preferred_height == height) {
            return SULFUR_STATUS_SUCCESS;
        }
        pane->layout.preferred_width = width;
        pane->layout.preferred_height = height;
        sulfur_pane_layout_dirty(pane);
        pane_changed(pane);
        return SULFUR_STATUS_SUCCESS;
    }
    if (pane->has_layout) {
        set_layout_bounds(pane, (sulfur_layout_rect){pane->bounds.x, pane->bounds.y, width, height});
    }
    pane->bounds.width = width;
    pane->bounds.height = height;
    (void)sulfur_pane_invalidate(pane);
    if (resized) {
        pane_changed(pane);
    }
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
    if (pane->parent != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    bool resized = pane->bounds.width != bounds->width || pane->bounds.height != bounds->height;
    bool moved = pane->bounds.x != bounds->x || pane->bounds.y != bounds->y;
    if (resized) {
        (void)sulfur_pane_invalidate(pane);
    }
    if (pane->has_layout && pane->parent == NULL) {
        set_layout_bounds(pane, (sulfur_layout_rect){bounds->x, bounds->y, bounds->width, bounds->height});
    }
    pane->bounds = *bounds;
    if (resized || moved) {
        pane_changed(pane);
    }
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
    if (pane->stacking_order != stacking_order) {
        pane->stacking_order = stacking_order;
        pane_changed(pane);
    }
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
    if (pane->visible != visible) {
        pane->visible = visible;
        pane_location_changed(pane);
        if (pane->has_layout) {
            sulfur_pane_layout_dirty(pane);
        }
        pane_changed(pane);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_layout_insets sulfur_layout_insets_uniform(double size)
{
    return sulfur_layout_insets_axes(size, size);
}

sulfur_layout_insets sulfur_layout_insets_axes(double horizontal, double vertical)
{
    return (sulfur_layout_insets){horizontal, vertical, horizontal, vertical};
}

static bool valid_dimension(double size)
{
    return isfinite(size) && size >= 0.0 && size <= INT32_MAX;
}

static bool valid_layout_insets(sulfur_layout_insets v)
{
    return valid_dimension(v.left) && valid_dimension(v.top) &&
        valid_dimension(v.right) && valid_dimension(v.bottom);
}

static bool valid_layout_size(sulfur_layout_size size)
{
    return size.mode >= SULFUR_LAYOUT_SIZE_CONTENT && size.mode <= SULFUR_LAYOUT_SIZE_FILL &&
        valid_dimension(size.value) && (size.mode != SULFUR_LAYOUT_SIZE_PERCENT || size.value <= 100.0) &&
        (size.mode != SULFUR_LAYOUT_SIZE_FILL || size.value > 0.0);
}

static sulfur_layout_rect layout_bounds(const sulfur_pane *pane)
{
    if (pane->has_layout) {
        return pane->layout_outer;
    }
    return (sulfur_layout_rect){pane->bounds.x, pane->bounds.y, pane->bounds.width, pane->bounds.height};
}

void sulfur_pane_layout_dirty(sulfur_pane *pane)
{
    for (; pane != NULL; pane = pane->parent) {
        ++pane->layout_revision;
        pane->layout_dirty = true;
        pane->measurement_dirty = true;
        if (pane->cache_valid) {
            (void)sulfur_pane_invalidate(pane);
        }
    }
}

static void enable_layout(sulfur_pane *pane)
{
    if (!pane->has_layout) {
        pane->layout_outer = layout_bounds(pane);
        pane->layout.preferred_width = pane->bounds.width;
        pane->layout.preferred_height = pane->bounds.height;
        pane->has_layout = true;
        pane->measurement_dirty = true;
        pane->layout_dirty = true;
    }
}

void sulfur_pane_attach_decoration(sulfur_pane *pane, const sulfur_pane_decoration_ops *ops, void *decoration)
{
    enable_layout(pane);
    pane->decoration_ops = ops;
    pane->decoration_clips_content = false;
    pane->decoration = decoration;
    sulfur_pane_layout_dirty(pane);
}

sulfur_status sulfur_pane_create_detached(sulfur_pane **pane)
{
    if (pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *pane = calloc(1U, sizeof(**pane));
    if (*pane == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    (*pane)->id = sulfur_pane_allocate_id();
    (*pane)->visible = true;
    enable_layout(*pane);
    sulfur_pane_layout_dirty(*pane);
    return SULFUR_STATUS_SUCCESS;
}

static bool same_layout_insets(sulfur_layout_insets a, sulfur_layout_insets b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

static bool same_layout(const sulfur_pane_layout *a, const sulfur_pane_layout *b)
{
    return a->mode == b->mode && a->horizontal == b->horizontal && a->vertical == b->vertical &&
        a->overflow == b->overflow && a->wrap == b->wrap && a->gap == b->gap && a->line_gap == b->line_gap &&
        same_layout_insets(a->padding, b->padding) && same_layout_insets(a->border, b->border) &&
        same_layout_insets(a->margin, b->margin) && a->min_width == b->min_width &&
        a->min_height == b->min_height && a->max_width == b->max_width && a->max_height == b->max_height &&
        a->preferred_width == b->preferred_width && a->preferred_height == b->preferred_height &&
        a->rtl == b->rtl;
}

static bool same_color(sulfur_graphics_color a, sulfur_graphics_color b)
{
    return a.red == b.red && a.green == b.green && a.blue == b.blue && a.alpha == b.alpha;
}

sulfur_status sulfur_pane_set_layout(sulfur_pane *pane, const sulfur_pane_layout *layout)
{
    if (pane == NULL || layout == NULL || layout->mode < SULFUR_PANE_LAYOUT_ABSOLUTE ||
        layout->mode > SULFUR_PANE_LAYOUT_COLUMN || layout->horizontal < SULFUR_LAYOUT_LEFT ||
        layout->horizontal > SULFUR_LAYOUT_STRETCH_X || layout->vertical < SULFUR_LAYOUT_TOP ||
        layout->vertical > SULFUR_LAYOUT_STRETCH_Y || layout->overflow < SULFUR_LAYOUT_CLIP ||
        layout->overflow > SULFUR_LAYOUT_VISIBLE || !valid_dimension(layout->gap) ||
        !valid_dimension(layout->line_gap) || !valid_layout_insets(layout->padding) ||
        !valid_layout_insets(layout->border) || !valid_layout_insets(layout->margin) ||
        !valid_dimension(layout->min_width) || !valid_dimension(layout->min_height) ||
        !valid_dimension(layout->max_width) || !valid_dimension(layout->max_height) ||
        !valid_dimension(layout->preferred_width) || !valid_dimension(layout->preferred_height) ||
        (layout->max_width > 0.0 && layout->max_width < layout->min_width) ||
        (layout->max_height > 0.0 && layout->max_height < layout->min_height)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pane->has_layout && same_layout(&pane->layout, layout)) {
        return SULFUR_STATUS_SUCCESS;
    }
    enable_layout(pane);
    pane->layout = *layout;
    sulfur_pane_layout_dirty(pane);
    pane_changed(pane);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_set_appearance(sulfur_pane *pane, const sulfur_pane_appearance *appearance)
{
    if (pane == NULL || appearance == NULL || !valid_dimension(appearance->radius) ||
        !isfinite(appearance->opacity) || appearance->opacity < 0.0f || appearance->opacity > 1.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_graphics_color colors[] = {appearance->background, appearance->border};
    for (size_t i = 0; i < sizeof colors / sizeof colors[0]; ++i) {
        sulfur_graphics_color color = colors[i];
        if (!(color.red >= 0.0f && color.red <= 1.0f && color.green >= 0.0f && color.green <= 1.0f &&
              color.blue >= 0.0f && color.blue <= 1.0f && color.alpha >= 0.0f && color.alpha <= 1.0f)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (pane->has_appearance && same_color(pane->appearance.background, appearance->background) &&
        same_color(pane->appearance.border, appearance->border) &&
        pane->appearance.radius == appearance->radius && pane->appearance.opacity == appearance->opacity) {
        return SULFUR_STATUS_SUCCESS;
    }
    enable_layout(pane);
    pane->appearance = *appearance;
    pane->has_appearance = true;
    (void)sulfur_pane_invalidate(pane);
    pane_changed(pane);
    return SULFUR_STATUS_SUCCESS;
}

static size_t find_layout_child(const sulfur_pane *pane, const sulfur_pane *child,
    const sulfur_ui_control *control)
{
    for (size_t i = 0; i < pane->child_count; ++i) {
        if (pane->children[i].child.pane == child && pane->children[i].child.control == control) {
            return i;
        }
    }
    return pane->child_count;
}

static bool pane_allows_parent(const sulfur_pane *pane, const sulfur_pane *parent)
{
    if (pane->decoration_ops != NULL && !pane->decoration_ops->allows_parent(pane->decoration, parent)) {
        return false;
    }
    for (size_t i = 0U; i < pane->child_count; ++i) {
        const sulfur_pane_layout_child *child = &pane->children[i];
        bool allowed = child->child.pane != NULL ? pane_allows_parent(child->child.pane, parent)
            : child->ops->allows_parent == NULL || child->ops->allows_parent(child->child.control, parent);
        if (!allowed) {
            return false;
        }
    }
    return true;
}

static void pane_location_changed(sulfur_pane *pane)
{
    if (pane->decoration_ops != NULL) {
        pane->decoration_ops->location_changed(pane->decoration);
    }
    for (size_t i = 0U; i < pane->child_count; ++i) {
        sulfur_pane_layout_child *child = &pane->children[i];
        if (child->child.pane != NULL) {
            pane_location_changed(child->child.pane);
        } else if (child->ops->location_changed != NULL) {
            child->ops->location_changed(child->child.control);
        }
    }
}

void sulfur_pane_set_tab_inactive(sulfur_pane *pane, bool inactive)
{
    if (pane->tab_inactive != inactive) {
        pane->tab_inactive = inactive;
        sulfur_pane_layout_dirty(pane);
        pane_location_changed(pane);
        pane_changed(pane);
    }
}

void sulfur_pane_set_reveal_extent(sulfur_pane *pane, bool horizontal, double extent)
{
    bool limited = extent >= 0.0;
    if (pane->reveal_limited == limited && (!limited ||
        (pane->reveal_extent == extent && pane->reveal_horizontal == horizontal))) {
        return;
    }
    bool was_hidden = pane->reveal_limited && pane->reveal_extent == 0.0;
    pane->reveal_limited = limited;
    pane->reveal_horizontal = horizontal;
    pane->reveal_extent = extent;
    sulfur_pane_layout_dirty(pane);
    if (was_hidden != (limited && extent == 0.0)) {
        pane_location_changed(pane);
    }
    pane_changed(pane);
}

static sulfur_status remove_layout_child(sulfur_pane *parent, size_t position, bool moving)
{
    sulfur_pane_layout_child child = parent->children[position];
    memmove(&parent->children[position], &parent->children[position + 1U],
        (--parent->child_count - position) * sizeof(*parent->children));
    if (child.child.pane != NULL) {
        child.child.pane->parent = NULL;
        child.child.pane->layout_dirty = true;
        if (!moving) {
            pane_location_changed(child.child.pane);
        }
    } else {
        child.ops->attach(child.child.control, NULL);
        if (!moving && child.ops->location_changed != NULL) {
            child.ops->location_changed(child.child.control);
        }
    }
    sulfur_pane_layout_dirty(parent);
    if (!moving && parent->decoration_ops != NULL) {
        parent->decoration_ops->child_removed(parent->decoration, &child.child);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_remove_child(sulfur_pane *parent, size_t position)
{
    if (parent == NULL || position >= parent->child_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_pane *child = parent->children[position].child.pane;
    bool marked = sulfur_pane_mark_changed(parent);
    sulfur_status status = remove_layout_child(parent, position, false);
    if (marked) {
        sulfur_pane_notify_changed(parent);
        if (child != NULL) {
            sulfur_pane_notify_changed(child);
        }
    }
    return status;
}

static sulfur_status insert_layout_child(sulfur_pane *parent, sulfur_pane *previous,
    size_t position, sulfur_pane_layout_child child)
{
    const sulfur_layout_item *item = &child.child.item;
    if (parent == NULL || position > parent->child_count || !valid_layout_size(item->width) ||
        !valid_layout_size(item->height) || !valid_dimension(item->shrink) ||
        !isfinite(item->x) || fabs(item->x) > INT32_MAX ||
        !isfinite(item->y) || fabs(item->y) > INT32_MAX ||
        item->horizontal < SULFUR_LAYOUT_LEFT || item->horizontal > SULFUR_LAYOUT_STRETCH_X ||
        item->vertical < SULFUR_LAYOUT_TOP || item->vertical > SULFUR_LAYOUT_STRETCH_Y) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (previous != parent && parent->child_count == parent->child_capacity) {
        size_t size = parent->child_capacity == 0U ? 8U : parent->child_capacity * 2U;
        if (size < parent->child_capacity || size > SIZE_MAX / sizeof(*parent->children)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_pane_layout_child *grown = realloc(parent->children, size * sizeof(*grown));
        if (grown == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        parent->children = grown;
        parent->child_capacity = size;
    }
    size_t old = previous == NULL ? 0U : find_layout_child(previous, child.child.pane, child.child.control);
    if (previous != NULL && old == previous->child_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool marked = sulfur_pane_mark_changed(parent);
    if (previous != NULL) {
        marked |= sulfur_pane_mark_changed(previous);
    } else if (child.child.pane != NULL) {
        marked |= sulfur_pane_mark_changed(child.child.pane);
    }
    if (previous != NULL) {
        (void)remove_layout_child(previous, old, true);
        if (previous == parent && position > parent->child_count) {
            position = parent->child_count;
        }
    }
    enable_layout(parent);
    memmove(&parent->children[position + 1U], &parent->children[position],
        (parent->child_count - position) * sizeof(*parent->children));
    parent->children[position] = child;
    ++parent->child_count;
    if (child.child.pane != NULL) {
        enable_layout(child.child.pane);
        child.child.pane->parent = parent;
        pane_location_changed(child.child.pane);
    } else {
        child.ops->attach(child.child.control, parent);
    }
    sulfur_pane_layout_dirty(parent);
    if (previous != NULL && previous != parent && previous->decoration_ops != NULL) {
        previous->decoration_ops->child_removed(previous->decoration, &child.child);
    }
    if (parent->decoration_ops != NULL) {
        parent->decoration_ops->child_order_changed(parent->decoration);
    }
    if (marked) {
        sulfur_pane_notify_changed(parent);
        if (previous != NULL && pane_root(previous) != pane_root(parent)) {
            sulfur_pane_notify_changed(previous);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_insert_pane(sulfur_pane *parent, sulfur_pane *child, size_t position,
    const sulfur_layout_item *item)
{
    if (parent == NULL || child == NULL || item == NULL || child->window != parent->window ||
        child->virtual_target != NULL || (child->window != NULL && child == child->window->default_pane)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (sulfur_pane *ancestor = parent; ancestor != NULL; ancestor = ancestor->parent) {
        if (ancestor == child) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (child->layout_modal != NULL || !pane_allows_parent(child, parent)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return insert_layout_child(parent, child->parent, position,
        (sulfur_pane_layout_child){.child = {.pane = child, .item = *item}});
}

sulfur_status sulfur_pane_insert_control_internal(sulfur_pane *parent, sulfur_pane *previous,
    sulfur_ui_control *control, const sulfur_pane_control_ops *ops, size_t position,
    const sulfur_layout_item *item)
{
    return insert_layout_child(parent, previous, position,
        (sulfur_pane_layout_child){.child = {.control = control, .item = *item}, .ops = ops});
}

void sulfur_pane_detach_control(sulfur_pane *parent, sulfur_ui_control *control)
{
    if (parent != NULL) {
        size_t index = find_layout_child(parent, NULL, control);
        if (index != parent->child_count) {
            (void)sulfur_pane_remove_child(parent, index);
        }
    }
}

void sulfur_pane_layout_destroy(sulfur_pane *pane)
{
    while (pane->lifetime != NULL) {
        sulfur_pane_lifetime *watch = pane->lifetime;
        pane->lifetime = watch->next;
        watch->destroyed(watch->user);
    }
    if (pane->parent != NULL) {
        size_t index = find_layout_child(pane->parent, pane, NULL);
        (void)sulfur_pane_remove_child(pane->parent, index);
    }
    if (pane->decoration_ops != NULL) {
        pane->decoration_ops->destroy(pane->decoration);
    }
    while (pane->child_count != 0U) {
        (void)sulfur_pane_remove_child(pane, pane->child_count - 1U);
    }
    free(pane->children);
}

size_t sulfur_pane_child_count(const sulfur_pane *pane)
{
    return pane != NULL ? pane->child_count : 0U;
}

sulfur_status sulfur_pane_get_child(const sulfur_pane *pane, size_t position, sulfur_pane_child *child)
{
    if (pane == NULL || child == NULL || position >= pane->child_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *child = pane->children[position].child;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_pane *sulfur_pane_get_parent(const sulfur_pane *pane)
{
    return pane != NULL ? pane->parent : NULL;
}

static double constrain_dimension(double value, double minimum, double maximum)
{
    double clamped = fmax(value, minimum);
    return maximum > 0.0 ? fmin(clamped, maximum) : clamped;
}

static double sized_dimension(sulfur_layout_size size, double preferred, double available, bool definite)
{
    if (size.mode == SULFUR_LAYOUT_SIZE_FIXED) {
        return size.value;
    }
    if (definite && size.mode == SULFUR_LAYOUT_SIZE_PERCENT) {
        return available * (size.value / 100.0);
    }
    if (definite && size.mode == SULFUR_LAYOUT_SIZE_FILL) {
        return available;
    }
    return preferred;
}

double sulfur_pane_axis_extent(sulfur_pane_axis_dimension dimension, double available, bool definite)
{
    return constrain_dimension(sized_dimension(dimension.size, dimension.preferred, available, definite),
        dimension.minimum, dimension.maximum);
}

static sulfur_layout_insets pane_content_insets(const sulfur_pane *pane)
{
    sulfur_layout_insets p = pane->layout.padding;
    sulfur_layout_insets b = pane->layout.border;
    return (sulfur_layout_insets){p.left + b.left, p.top + b.top, p.right + b.right, p.bottom + b.bottom};
}

sulfur_status sulfur_pane_measure(sulfur_pane *pane, double *width, double *height)
{
    if (pane == NULL || width == NULL || height == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!pane->has_layout) {
        *width = pane->bounds.width;
        *height = pane->bounds.height;
        return SULFUR_STATUS_SUCCESS;
    }
    if (!pane->measurement_dirty) {
        *width = pane->measured_width;
        *height = pane->measured_height;
        return SULFUR_STATUS_SUCCESS;
    }
    bool row = pane->layout.mode == SULFUR_PANE_LAYOUT_ROW;
    pane->resolved_rtl = pane->layout.rtl;
    double children_width = 0.0, children_height = 0.0;
    double absolute_width = 0.0, absolute_height = 0.0;
    size_t count = 0U;
    for (size_t i = 0; i < pane->child_count; ++i) {
        sulfur_pane_layout_child *entry = &pane->children[i];
        sulfur_pane_layout_metrics *m = &entry->metrics;
        sulfur_pane *child = entry->child.pane;
        sulfur_status status;
        if (child != NULL) {
            if (child->reveal_limited && child->reveal_extent == 0.0) {
                entry->participating = false;
                continue;
            }
            *m = (sulfur_pane_layout_metrics){
                .min_width = child->layout.min_width, .min_height = child->layout.min_height,
                .max_width = child->layout.max_width, .max_height = child->layout.max_height,
                .margin = child->layout.margin, .visible = child->visible && !child->tab_inactive && !child->destroy_pending,
            };
            status = sulfur_pane_measure(child, &m->width, &m->height);
            if (child->reveal_limited) {
                if (child->reveal_horizontal) {
                    m->width = m->min_width = m->max_width = child->reveal_extent;
                } else {
                    m->height = m->min_height = m->max_height = child->reveal_extent;
                }
            }
        } else {
            status = entry->ops->measure(entry->child.control, m);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const sulfur_layout_item *item = &entry->child.item;
        pane->resolved_rtl |= child ? child->resolved_rtl : m->rtl;
        entry->participating = m->visible || item->reserve_hidden;
        if (!entry->participating) {
            continue;
        }
        double w = constrain_dimension(sized_dimension(item->width, m->width, 0, false),
            m->min_width, m->max_width) + m->margin.left + m->margin.right;
        double h = constrain_dimension(sized_dimension(item->height, m->height, 0, false),
            m->min_height, m->max_height) + m->margin.top + m->margin.bottom;
        if (item->absolute || pane->layout.mode == SULFUR_PANE_LAYOUT_ABSOLUTE) {
            absolute_width = fmax(absolute_width, item->x + w);
            absolute_height = fmax(absolute_height, item->y + h);
            continue;
        }
        children_width = row ? children_width + w : fmax(children_width, w);
        children_height = row ? fmax(children_height, h) : children_height + h;
        ++count;
    }
    if (count > 1U) {
        double gap = (double)(count - 1U) * pane->layout.gap;
        if (row) {
            children_width += gap;
        } else {
            children_height += gap;
        }
    }
    sulfur_layout_insets inset = pane_content_insets(pane);
    double w = pane->layout.preferred_width;
    double h = pane->layout.preferred_height;
    if (pane->layout.overflow != SULFUR_LAYOUT_SCROLL || pane->measure_scroll_content) {
        w = fmax(w, fmax(children_width, absolute_width));
        h = fmax(h, fmax(children_height, absolute_height));
    }
    if (pane->decoration_ops != NULL) {
        unsigned state = UINT_MAX;
        sulfur_layout_insets occupied = pane->decoration_ops->insets(pane->decoration,
            (sulfur_layout_rect){0.0, 0.0, INT32_MAX, INT32_MAX}, &state);
        w += occupied.left + occupied.right;
        h += occupied.top + occupied.bottom;
    }
    pane->measured_width = constrain_dimension(w + inset.left + inset.right,
        pane->layout.min_width, pane->layout.max_width);
    pane->measured_height = constrain_dimension(h + inset.top + inset.bottom,
        pane->layout.min_height, pane->layout.max_height);
    pane->measurement_dirty = false;
    *width = pane->measured_width;
    *height = pane->measured_height;
    return SULFUR_STATUS_SUCCESS;
}

static double main_margin(const sulfur_pane_layout_child *entry, bool row)
{
    const sulfur_layout_insets m = entry->metrics.margin;
    return row ? m.left + m.right : m.top + m.bottom;
}

static bool in_line(const sulfur_pane_layout_child *entry)
{
    return entry->participating && !entry->child.item.absolute;
}

static double limited_main(const sulfur_pane_layout_child *entry, bool row, double value)
{
    return constrain_dimension(value, row ? entry->metrics.min_width : entry->metrics.min_height,
        row ? entry->metrics.max_width : entry->metrics.max_height);
}

static double line_base(const sulfur_pane *pane, size_t start, size_t end, bool row,
    double space, bool adjust)
{
    double margin = 0.0;
    size_t count = 0;
    for (size_t i = start; i < end; ++i) {
        const sulfur_pane_layout_child *entry = &pane->children[i];
        if (in_line(entry)) {
            margin += main_margin(entry, row);
            ++count;
        }
    }
    if (count > 1U) {
        margin += (double)(count - 1U) * pane->layout.gap;
    }
    return adjust ? fmax(0.0, space - margin) : margin;
}

static size_t line_end(const sulfur_pane *pane, size_t start, bool row, double main_space)
{
    if (!pane->layout.wrap) {
        return pane->child_count;
    }
    double reserved = 0.0, intrinsic = 0.0, percentage = 0.0;
    bool constrained_percentages = false;
    bool started = false;
    for (size_t i = start; i < pane->child_count; ++i) {
        const sulfur_pane_layout_child *entry = &pane->children[i];
        if (!in_line(entry)) {
            continue;
        }
        const sulfur_layout_size size = row ? entry->child.item.width : entry->child.item.height;
        reserved += main_margin(entry, row) + (started ? pane->layout.gap : 0.0);
        if (size.mode == SULFUR_LAYOUT_SIZE_PERCENT) {
            percentage += size.value / 100.0;
            constrained_percentages |= limited_main(entry, row, 0.0) > 0.0 ||
                limited_main(entry, row, main_space * (size.value / 100.0)) < main_space * (size.value / 100.0);
        } else {
            double preferred = row ? entry->metrics.width : entry->metrics.height;
            intrinsic += limited_main(entry, row, sized_dimension(size, preferred, 0, false));
        }
        const double base = fmax(0.0, main_space - reserved);
        double estimated = reserved + intrinsic;
        if (constrained_percentages) {
            for (size_t j = start; j <= i; ++j) {
                const sulfur_pane_layout_child *candidate = &pane->children[j];
                const sulfur_layout_size dimension = row ? candidate->child.item.width : candidate->child.item.height;
                if (in_line(candidate) && dimension.mode == SULFUR_LAYOUT_SIZE_PERCENT) {
                    estimated += limited_main(candidate, row, base * (dimension.value / 100.0));
                }
            }
        } else {
            estimated += percentage * base;
        }
        if (started && estimated > main_space) {
            return i;
        }
        started = true;
    }
    return pane->child_count;
}

double sulfur_pane_axis_fill_unit(size_t count, double budget, sulfur_pane_axis_dimension_fn get, const void *items)
{
    long double weight = 0.0L, upper = 0.0L;
    for (size_t i = 0U; i < count; ++i) {
        sulfur_pane_axis_dimension dimension = get(items, i);
        if (dimension.size.mode == SULFUR_LAYOUT_SIZE_FILL) {
            weight += dimension.size.value;
        }
    }
    if (weight <= 0.0) {
        return 0.0;
    }
    long double unit = (long double)budget / weight;
    bool constrained = false;
    for (size_t i = 0U; i < count; ++i) {
        sulfur_pane_axis_dimension dimension = get(items, i);
        if (dimension.size.mode == SULFUR_LAYOUT_SIZE_FILL) {
            double ideal = (double)(unit * dimension.size.value);
            constrained |= ideal != constrain_dimension(ideal, dimension.minimum, dimension.maximum);
            if (dimension.size.value > 0.0) {
                upper = fmaxl(upper, (long double)budget / dimension.size.value);
            }
        }
    }
    if (constrained) {
        long double lower = 0.0L;
        for (unsigned step = 0; step < 64U; ++step) {
            unit = lower == 0.0L && upper > 2.0L ? sqrtl(upper)
                : lower > 0.0L && upper / lower > 4.0L ? sqrtl(lower) * sqrtl(upper)
                : lower * 0.5L + upper * 0.5L;
            double total = 0.0;
            for (size_t i = 0U; i < count; ++i) {
                sulfur_pane_axis_dimension dimension = get(items, i);
                if (dimension.size.mode == SULFUR_LAYOUT_SIZE_FILL) {
                    total += constrain_dimension((double)(unit * dimension.size.value),
                        dimension.minimum, dimension.maximum);
                }
            }
            if (fabs(total - budget) < 1e-9 || lower == unit || upper == unit) {
                break;
            }
            if (total > budget) {
                upper = unit;
            } else {
                lower = unit;
            }
        }
    }
    return (double)unit;
}

typedef struct pane_axis_line {
    const sulfur_pane_layout_child *entries;
    bool row;
} pane_axis_line;

static sulfur_pane_axis_dimension get_line_dimension(const void *items, size_t index)
{
    const pane_axis_line *line = items;
    const sulfur_pane_layout_child *entry = &line->entries[index];
    if (!in_line(entry)) {
        return (sulfur_pane_axis_dimension){0};
    }
    return (sulfur_pane_axis_dimension){
        .size = line->row ? entry->child.item.width : entry->child.item.height,
        .minimum = line->row ? entry->metrics.min_width : entry->metrics.min_height,
        .maximum = line->row ? entry->metrics.max_width : entry->metrics.max_height,
    };
}

static void grow_fill(sulfur_pane *pane, size_t begin, size_t end, bool row, double extra)
{
    pane_axis_line line = {.entries = pane->children + begin, .row = row};
    double budget = extra;
    bool has_fill = false;
    for (size_t i = begin; i < end; ++i) {
        if (get_line_dimension(&line, i - begin).size.mode == SULFUR_LAYOUT_SIZE_FILL) {
            budget += pane->children[i].main;
            has_fill = true;
        }
    }
    if (!has_fill) return;
    double unit = sulfur_pane_axis_fill_unit(end - begin, budget, get_line_dimension, &line);
    pane->fill_unit = unit;
    for (size_t i = begin; i < end; ++i) {
        sulfur_pane_layout_child *entry = &pane->children[i];
        sulfur_layout_size size = row ? entry->child.item.width : entry->child.item.height;
        if (in_line(entry) && size.mode == SULFUR_LAYOUT_SIZE_FILL) {
            entry->main = limited_main(entry, row, (double)(unit * size.value));
        }
    }
}

static void shrink_line(sulfur_pane *pane, size_t begin, size_t end, bool row, double amount)
{
    while (amount > 1e-8) {
        double weight = 0.0;
        for (size_t i = begin; i < end; ++i) {
            const sulfur_pane_layout_child *entry = &pane->children[i];
            if (in_line(entry) && entry->main > limited_main(entry, row, 0.0)) {
                weight += entry->child.item.shrink;
            }
        }
        if (weight <= 0.0) {
            break;
        }
        double spent = 0.0;
        for (size_t i = begin; i < end; ++i) {
            sulfur_pane_layout_child *entry = &pane->children[i];
            if (in_line(entry) && entry->child.item.shrink > 0.0 &&
                entry->main > limited_main(entry, row, 0.0)) {
                double share = amount * (entry->child.item.shrink / weight);
                double next = limited_main(entry, row, entry->main - share);
                spent += entry->main - next;
                entry->main = next;
            }
        }
        if (spent <= 1e-8) {
            break;
        }
        amount -= spent;
    }
}

static double align_offset(int alignment, double available)
{
    return fmax(0.0, available) * (alignment == 1 ? 0.5 : alignment == 2 ? 1.0 : 0.0);
}

static void set_layout_bounds(sulfur_pane *pane, sulfur_layout_rect bounds)
{
    if (pane->layout_outer.x == bounds.x && pane->layout_outer.y == bounds.y &&
        pane->layout_outer.width == bounds.width && pane->layout_outer.height == bounds.height) {
        return;
    }
    bool moved = pane->layout_outer.x != bounds.x || pane->layout_outer.y != bounds.y;
    pane->layout_outer = bounds;
    pane->layout_dirty = true;
    double x = round(bounds.x), y = round(bounds.y);
    sulfur_window_rect pixels = {
        .x = (int32_t)fmax(INT32_MIN, fmin(INT32_MAX, x)),
        .y = (int32_t)fmax(INT32_MIN, fmin(INT32_MAX, y)),
        .width = (uint32_t)fmin(INT32_MAX, fmax(0.0, round(bounds.x + bounds.width) - x)),
        .height = (uint32_t)fmin(INT32_MAX, fmax(0.0, round(bounds.y + bounds.height) - y)),
    };
    if (pixels.width != pane->bounds.width || pixels.height != pane->bounds.height ||
        (moved && pane->parent != NULL && !pane->buffered && !pane->policy_buffered)) {
        (void)sulfur_pane_invalidate(pane);
    }
    pane->bounds = pixels;
}

static sulfur_status resolve_pane(sulfur_pane *pane);

static sulfur_status place_layout_child(sulfur_pane *parent, sulfur_pane_layout_child *entry,
    sulfur_layout_rect bounds, sulfur_ui_control *previous_in_line)
{
    parent->scroll.content_width = fmax(parent->scroll.content_width,
        bounds.x + bounds.width + entry->metrics.margin.right);
    parent->scroll.content_height = fmax(parent->scroll.content_height,
        bounds.y + bounds.height + entry->metrics.margin.bottom);
    if (parent->resolved_rtl && parent->layout.mode != SULFUR_PANE_LAYOUT_ABSOLUTE &&
        !entry->child.item.absolute) {
        bounds.x = parent->layout_content.width - bounds.x - bounds.width + parent->scroll.x;
    } else {
        bounds.x -= parent->scroll.x;
    }
    bounds.x += parent->layout_content.x;
    bounds.y += parent->layout_content.y - parent->scroll.y;
    if (entry->child.pane == NULL) {
        entry->ops->arrange(entry->child.control, bounds, previous_in_line);
        return SULFUR_STATUS_SUCCESS;
    }
    set_layout_bounds(entry->child.pane, bounds);
    return resolve_pane(entry->child.pane);
}

static sulfur_status arrange_children(sulfur_pane *pane, double width, double *wrapped_height);

sulfur_status sulfur_pane_wrapped_height(sulfur_pane *pane, double width, double *height)
{
    sulfur_layout_insets inset = pane_content_insets(pane);
    double wrapped = 0;
    sulfur_status status = arrange_children(pane, fmax(0, width - inset.left - inset.right), &wrapped);
    if (status == SULFUR_STATUS_SUCCESS)
        *height = fmax(*height, wrapped + inset.top + inset.bottom);
    return status;
}

static sulfur_status content_height(sulfur_pane_layout_child *entry, double width, double *height)
{
    sulfur_pane *child = entry->child.pane;
    if (child && child->layout.wrap && child->layout.mode == SULFUR_PANE_LAYOUT_ROW &&
        entry->child.item.height.mode == SULFUR_LAYOUT_SIZE_CONTENT) {
        return sulfur_pane_wrapped_height(child, width, height);
    }
    return entry->ops != NULL && entry->child.item.height.mode == SULFUR_LAYOUT_SIZE_CONTENT &&
        entry->ops->height_for_width != NULL
        ? entry->ops->height_for_width(entry->child.control, width, height) : SULFUR_STATUS_SUCCESS;
}

static sulfur_status arrange_children(sulfur_pane *pane, double width, double *wrapped_height)
{
    bool row = pane->layout.mode == SULFUR_PANE_LAYOUT_ROW;
    bool absolute = pane->layout.mode == SULFUR_PANE_LAYOUT_ABSOLUTE;
    double height = pane->layout_content.height;
    double main_space = row ? width : height, cross_space = row ? height : width;
    double line_origin = 0.0;
    pane->fill_unit = 0.0;
    for (size_t begin = 0; !absolute && begin < pane->child_count;) {
        size_t end = line_end(pane, begin, row, main_space);
        double available = line_base(pane, begin, end, row, main_space, true);
        double used = 0.0, line_cross = 0.0;
        for (size_t i = begin; i < end; ++i) {
            sulfur_pane_layout_child *entry = &pane->children[i];
            if (!in_line(entry)) {
                continue;
            }
            const sulfur_layout_item *item = &entry->child.item;
            const sulfur_pane_layout_metrics m = entry->metrics;
            const sulfur_layout_size main = row ? item->width : item->height;
            const sulfur_layout_size cross = row ? item->height : item->width;
            double margins = row ? m.margin.top + m.margin.bottom : m.margin.left + m.margin.right;
            double proposed = sized_dimension(cross, row ? m.height : m.width,
                fmax(0.0, cross_space - margins), true);
            entry->cross = constrain_dimension(proposed, row ? m.min_height : m.min_width,
                row ? m.max_height : m.max_width);
            double preferred_main = row ? m.width : m.height;
            if (!row) {
                bool stretch = (item->align_horizontal ? item->horizontal : pane->layout.horizontal) ==
                    SULFUR_LAYOUT_STRETCH_X;
                double measured_width = (item->width.mode == SULFUR_LAYOUT_SIZE_FILL ||
                    (stretch && item->width.mode == SULFUR_LAYOUT_SIZE_CONTENT && !pane->layout.wrap))
                    ? constrain_dimension(fmax(0, cross_space - margins), m.min_width, m.max_width) : entry->cross;
                sulfur_status status = content_height(entry, measured_width, &preferred_main);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
            entry->main = limited_main(entry, row, main.mode == SULFUR_LAYOUT_SIZE_FILL ? 0.0 :
                sized_dimension(main, preferred_main, available, true));
            used += entry->main;
            line_cross = fmax(line_cross, entry->cross + margins);
        }
        if (!pane->layout.wrap) {
            line_cross = cross_space;
        }
        double shortage = used + line_base(pane, begin, end, row, main_space, false) - main_space;
        if (shortage < 0.0) {
            grow_fill(pane, begin, end, row, -shortage);
        } else {
            shrink_line(pane, begin, end, row, shortage);
        }
        for (size_t i = begin; row && i < end; ++i) {
            sulfur_pane_layout_child *entry = &pane->children[i];
            if (!in_line(entry)) {
                continue;
            }
            double height = entry->cross;
            sulfur_status status = content_height(entry, entry->main, &height);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            sulfur_pane_layout_metrics m = entry->metrics;
            entry->cross = constrain_dimension(height, m.min_height, m.max_height);
            if (pane->layout.wrap) {
                line_cross = fmax(line_cross, entry->cross + m.margin.top + m.margin.bottom);
            }
        }
        if (wrapped_height) {
            *wrapped_height = line_origin + line_cross;
            line_origin = *wrapped_height + pane->layout.line_gap;
            begin = end;
            continue;
        }
        double total = line_base(pane, begin, end, row, main_space, false);
        for (size_t i = begin; i < end; ++i) {
            if (in_line(&pane->children[i])) {
                total += pane->children[i].main;
            }
        }
        double position = align_offset(row ? (int)pane->layout.horizontal : (int)pane->layout.vertical,
            main_space - total);
        sulfur_ui_control *previous_in_line = NULL;
        for (size_t i = begin; i < end; ++i) {
            sulfur_pane_layout_child *entry = &pane->children[i];
            if (!in_line(entry)) {
                continue;
            }
            sulfur_layout_insets m = entry->metrics.margin;
            const sulfur_layout_item *item = &entry->child.item;
            int align = row ? (int)(item->align_vertical ? item->vertical : pane->layout.vertical)
                : (int)(item->align_horizontal ? item->horizontal : pane->layout.horizontal);
            const sulfur_layout_size cross = row ? item->height : item->width;
            double available_cross = fmax(0.0, line_cross - (row ? m.top + m.bottom : m.left + m.right));
            double size = entry->cross;
            if ((align == 3 && cross.mode == SULFUR_LAYOUT_SIZE_CONTENT) || cross.mode == SULFUR_LAYOUT_SIZE_FILL) {
                size = constrain_dimension(available_cross,
                    row ? entry->metrics.min_height : entry->metrics.min_width,
                    row ? entry->metrics.max_height : entry->metrics.max_width);
            }
            position += row ? m.left : m.top;
            double other = line_origin + (row ? m.top : m.left) + align_offset(align, available_cross - size);
            sulfur_layout_rect bounds = row ? (sulfur_layout_rect){position, other, entry->main, size}
                : (sulfur_layout_rect){other, position, size, entry->main};
            sulfur_status status = place_layout_child(pane, entry, bounds, previous_in_line);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            previous_in_line = entry->metrics.visible ? entry->child.control : NULL;
            position += entry->main + (row ? m.right : m.bottom) + pane->layout.gap;
        }
        line_origin += line_cross + pane->layout.line_gap;
        begin = end;
    }
    if (wrapped_height) return SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; i < pane->child_count; ++i) {
        sulfur_pane_layout_child *entry = &pane->children[i];
        const sulfur_layout_item *item = &entry->child.item;
        if (!entry->participating || (!absolute && !item->absolute)) {
            continue;
        }
        sulfur_pane_layout_metrics m = entry->metrics;
        double resolved_width = constrain_dimension(sized_dimension(item->width, m.width,
            fmax(0.0, width - m.margin.left - m.margin.right), true), m.min_width, m.max_width);
        sulfur_status measured = content_height(entry, resolved_width, &m.height);
        if (measured != SULFUR_STATUS_SUCCESS) {
            return measured;
        }
        sulfur_layout_rect bounds = {item->x + m.margin.left, item->y + m.margin.top,
            resolved_width,
            constrain_dimension(sized_dimension(item->height, m.height,
                fmax(0.0, height - m.margin.top - m.margin.bottom), true), m.min_height, m.max_height)};
        sulfur_status status = place_layout_child(pane, entry, bounds, NULL);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resolve_pane(sulfur_pane *pane)
{
    if (!pane->has_layout || !pane->layout_dirty) {
        return SULFUR_STATUS_SUCCESS;
    }
    double width, height;
    sulfur_status status = sulfur_pane_measure(pane, &width, &height);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_layout_insets inset = pane_content_insets(pane);
    sulfur_layout_rect outer = pane->layout_outer;
    sulfur_layout_rect inner = {outer.x + (pane->resolved_rtl ? inset.right : inset.left), outer.y + inset.top,
        fmax(0.0, outer.width - inset.left - inset.right), fmax(0.0, outer.height - inset.top - inset.bottom)};
    const sulfur_pane_decoration_ops *ops = pane->decoration_ops;
    unsigned decoration_state = UINT_MAX;
    sulfur_layout_insets occupied = ops == NULL ? (sulfur_layout_insets){0}
        : ops->insets(pane->decoration, inner, &decoration_state);
    unsigned passes = ops == NULL ? 2U : 5U;
    for (unsigned pass = 0U; pass < passes; ++pass) {
        pane->layout_content = (sulfur_layout_rect){inner.x + occupied.left, inner.y + occupied.top,
            fmax(0.0, inner.width - occupied.left - occupied.right),
            fmax(0.0, inner.height - occupied.top - occupied.bottom)};
        pane->scroll.content_width = fmax(pane->layout_content.width, pane->layout.preferred_width);
        pane->scroll.content_height = fmax(pane->layout_content.height, pane->layout.preferred_height);
        status = arrange_children(pane, pane->layout_content.width, NULL);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        bool scrollable = pane->layout.overflow == SULFUR_LAYOUT_SCROLL;
        pane->scroll.max_x = scrollable ? pane->scroll.content_width - pane->layout_content.width : 0.0;
        pane->scroll.max_y = scrollable ? pane->scroll.content_height - pane->layout_content.height : 0.0;
        unsigned previous_state = decoration_state;
        if (ops != NULL) {
            occupied = ops->insets(pane->decoration, inner, &decoration_state);
        }
        if (decoration_state != previous_state) {
            continue;
        }
        double x = fmin(pane->scroll.x, pane->scroll.max_x);
        double y = fmin(pane->scroll.y, pane->scroll.max_y);
        if (x == pane->scroll.x && y == pane->scroll.y) {
            break;
        }
        pane->scroll.x = x;
        pane->scroll.y = y;
    }
    if (ops != NULL) {
        status = ops->arrange(pane->decoration, inner, decoration_state);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    pane->layout_dirty = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_pane_arrange_decoration_child(sulfur_pane *pane, sulfur_layout_rect bounds)
{
    set_layout_bounds(pane, bounds);
    return resolve_pane(pane);
}

sulfur_status sulfur_pane_resize_pair(sulfur_pane *parent, sulfur_pane *first, sulfur_pane *second,
    double first_size, double second_size, bool fixed)
{
    size_t left = find_layout_child(parent, first, NULL);
    size_t right = find_layout_child(parent, second, NULL);
    if (left == parent->child_count || right == parent->child_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool row = parent->layout.mode == SULFUR_PANE_LAYOUT_ROW;
    sulfur_layout_size *a = row ? &parent->children[left].child.item.width : &parent->children[left].child.item.height;
    sulfur_layout_size *b = row ? &parent->children[right].child.item.width : &parent->children[right].child.item.height;
    double unit = parent->fill_unit > 0.0 ? parent->fill_unit : 1.0;
    sulfur_layout_size x = fixed ? (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, first_size}
        : (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FILL, fmax(1e-9, first_size / unit)};
    sulfur_layout_size y = fixed ? (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, second_size}
        : (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FILL, fmax(1e-9, second_size / unit)};
    if (x.mode == a->mode && x.value == a->value && y.mode == b->mode && y.value == b->value) {
        return SULFUR_STATUS_SUCCESS;
    }
    *a = x;
    *b = y;
    sulfur_pane_layout_dirty(parent);
    sulfur_status status = sulfur_pane_resolve_layout(parent);
    pane_changed(parent);
    return status;
}

sulfur_status sulfur_pane_resolve_layout(sulfur_pane *pane)
{
    if (pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    while (pane->parent != NULL) {
        pane = pane->parent;
    }
    return resolve_pane(pane);
}

sulfur_status sulfur_pane_arrange(sulfur_pane *pane, sulfur_layout_rect bounds)
{
    if (pane == NULL || pane->parent != NULL || pane->virtual_target != NULL ||
        (pane->window != NULL && pane == pane->window->default_pane) || !isfinite(bounds.x) || fabs(bounds.x) > INT32_MAX ||
        !isfinite(bounds.y) || fabs(bounds.y) > INT32_MAX || !valid_dimension(bounds.width) ||
        !valid_dimension(bounds.height)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    enable_layout(pane);
    sulfur_layout_rect previous = pane->layout_outer;
    set_layout_bounds(pane, bounds);
    sulfur_status status = resolve_pane(pane);
    if (previous.x != bounds.x || previous.y != bounds.y || previous.width != bounds.width ||
        previous.height != bounds.height) {
        pane_changed(pane);
    }
    return status;
}

sulfur_status sulfur_pane_get_layout_bounds(sulfur_pane *pane, sulfur_layout_rect *outer,
    sulfur_layout_rect *content)
{
    if (pane == NULL || (outer == NULL && content == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_pane_resolve_layout(pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        if (outer != NULL) {
            *outer = layout_bounds(pane);
        }
        if (content != NULL) {
            *content = pane->has_layout ? pane->layout_content : layout_bounds(pane);
        }
    }
    return status;
}

sulfur_status sulfur_pane_set_scroll(sulfur_pane *pane, double x, double y)
{
    if (pane == NULL || !isfinite(x) || !isfinite(y) || pane->layout.overflow != SULFUR_LAYOUT_SCROLL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_pane_resolve_layout(pane);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    x = fmax(0.0, fmin(x, pane->scroll.max_x));
    y = fmax(0.0, fmin(y, pane->scroll.max_y));
    if (x != pane->scroll.x || y != pane->scroll.y) {
        pane->scroll.x = x;
        pane->scroll.y = y;
        pane->layout_dirty = true;
        for (sulfur_pane *ancestor = pane; ancestor != NULL; ancestor = ancestor->parent) {
            (void)sulfur_pane_invalidate(ancestor);
            if (!ancestor->decoration_child) {
                break;
            }
        }
        status = resolve_pane(pane);
        pane_changed(pane);
    }
    return status;
}

sulfur_status sulfur_pane_get_scroll(sulfur_pane *pane, sulfur_pane_scroll *scroll)
{
    if (pane == NULL || scroll == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_pane_resolve_layout(pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        *scroll = pane->scroll;
    }
    return status;
}

double sulfur_pane_scroll_by(sulfur_pane *pane, bool vertical, double delta)
{
    for (; pane != NULL && fabs(delta) > 1e-8; pane = pane->parent) {
        if (pane->layout.overflow != SULFUR_LAYOUT_SCROLL) {
            continue;
        }
        double before = vertical ? pane->scroll.y : pane->scroll.x;
        if (sulfur_pane_set_scroll(pane, pane->scroll.x + (vertical ? 0 : delta),
            pane->scroll.y + (vertical ? delta : 0)) == SULFUR_STATUS_SUCCESS) {
            delta -= (vertical ? pane->scroll.y : pane->scroll.x) - before;
        }
    }
    return delta;
}

bool sulfur_pane_layout_visible(const sulfur_pane *pane)
{
    for (; pane != NULL; pane = pane->parent) {
        if (!pane->visible || pane->tab_inactive || pane->destroy_pending ||
            (pane->reveal_limited && pane->reveal_extent == 0.0)) {
            return false;
        }
    }
    return true;
}

static sulfur_layout_rect intersect_layout(sulfur_layout_rect left, sulfur_layout_rect right)
{
    double x = fmax(left.x, right.x), y = fmax(left.y, right.y);
    return (sulfur_layout_rect){x, y,
        fmax(0.0, fmin(left.x + left.width, right.x + right.width) - x),
        fmax(0.0, fmin(left.y + left.height, right.y + right.height) - y)};
}

sulfur_layout_rect sulfur_pane_layout_clip(const sulfur_pane *pane, bool include_self)
{
    sulfur_layout_rect clip = {-FLT_MAX, -FLT_MAX, 2.0 * FLT_MAX, 2.0 * FLT_MAX};
    const sulfur_pane *child = include_self ? NULL : pane;
    for (const sulfur_pane *p = include_self ? pane : pane->parent; p != NULL; child = p, p = p->parent) {
        if (child != NULL && child->decoration_child) {
            clip = intersect_layout(clip, layout_bounds(p));
        } else if (p->layout.overflow != SULFUR_LAYOUT_VISIBLE || p->decoration_clips_content || p->reveal_limited) {
            clip = intersect_layout(clip, p->has_layout ? p->layout_content : layout_bounds(p));
        }
    }
    return clip;
}

sulfur_layout_rect sulfur_pane_decoration_clip(const sulfur_pane *pane)
{
    return intersect_layout(layout_bounds(pane), sulfur_pane_layout_clip(pane, false));
}

bool sulfur_pane_layout_contains(const sulfur_pane *pane, double x, double y)
{
    if (pane == NULL) {
        return true;
    }
    sulfur_layout_rect clip = sulfur_pane_layout_clip(pane, true);
    return sulfur_pane_layout_visible(pane) && x >= clip.x && y >= clip.y &&
        x < clip.x + clip.width && y < clip.y + clip.height;
}

static sulfur_pane *pane_at(sulfur_pane *pane, double x, double y, bool scrolling)
{
    if (!sulfur_pane_layout_contains(pane, x, y)) {
        return NULL;
    }
    sulfur_pane *target = NULL;
    sulfur_pane *branch = NULL;
    for (size_t i = pane->child_count; i > 0; --i) {
        sulfur_pane *child = pane->children[i - 1U].child.pane;
        if (child == NULL || (branch != NULL && child->stacking_order <= branch->stacking_order)) {
            continue;
        }
        sulfur_pane *candidate = pane_at(child, x, y, scrolling);
        if (candidate != NULL) {
            target = candidate;
            branch = child;
        }
    }
    const sulfur_layout_rect bounds = layout_bounds(pane);
    const bool inside = x >= bounds.x && x < bounds.x + bounds.width && y >= bounds.y && y < bounds.y + bounds.height;
    if (target == NULL && (scrolling ? pane->layout.overflow == SULFUR_LAYOUT_SCROLL : pane->input != NULL && inside)) {
        target = pane;
    }
    return target;
}

static sulfur_pane *scroll_target(sulfur_pane *pane, double x, double y)
{
    return pane_at(pane, x, y, true);
}

sulfur_status sulfur_pane_scroll_at(sulfur_pane *pane, double x, double y,
    double dx, double dy, bool *handled)
{
    if (pane == NULL || handled == NULL || !isfinite(x) || !isfinite(y) ||
        !isfinite(dx) || !isfinite(dy)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *handled = false;
    sulfur_status status = sulfur_pane_resolve_layout(pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_pane *target = scroll_target(pane, x, y);
        if (target != NULL) {
            *handled = sulfur_pane_scroll_by(target, false, dx) != dx;
            *handled |= sulfur_pane_scroll_by(target, true, dy) != dy;
        }
    }
    return status;
}

static sulfur_pane *find_input_pane(sulfur_pane *pane, uint64_t id)
{
    if (id == 0 || pane->id == id) return id == 0 ? NULL : pane;
    for (size_t i = 0; i < pane->child_count; ++i) {
        sulfur_pane *child = pane->children[i].child.pane;
        if (child != NULL) {
            sulfur_pane *found = find_input_pane(child, id);
            if (found != NULL) return found;
        }
    }
    return NULL;
}

static sulfur_pane *input_target(sulfur_pane *root, uint64_t id)
{
    sulfur_window *window = root->window;
    if (window == NULL || window->default_pane != root) return find_input_pane(root, id);
    for (size_t i = 0; i < window->pane_count; ++i) {
        sulfur_pane *pane = window->panes[i];
        if (pane->parent == NULL) {
            sulfur_pane *found = find_input_pane(pane, id);
            if (found != NULL) return found;
        }
    }
    return NULL;
}

static sulfur_status dispatch_pane_input(sulfur_pane *pane, const sulfur_input_event *event,
    sulfur_pane_input_result *result)
{
    *result = (sulfur_pane_input_result){0};
    if (pane == NULL || pane->input == NULL) return SULFUR_STATUS_SUCCESS;
    const sulfur_layout_rect bounds = layout_bounds(pane);
    sulfur_input_event local = *event;
    local.x -= bounds.x;
    local.y -= bounds.y;
    return pane->input(pane, &local, (sulfur_layout_rect){0, 0, bounds.width, bounds.height}, result, pane->input_user);
}

sulfur_status sulfur_pane_set_input_handler(sulfur_pane *pane, sulfur_pane_input_function handler, void *user)
{
    if (pane == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    pane->input = handler;
    pane->input_user = user;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status set_pane_focus(sulfur_pane *root, uint64_t focus, const sulfur_input_event *event)
{
    sulfur_pane_input_state *state = &root->input_state;
    if (state->focus == focus) return SULFUR_STATUS_SUCCESS;
    const uint64_t old = state->focus;
    state->focus = focus;
    if (state->capture == old) state->capture = 0;
    sulfur_input_event change = {.kind = SULFUR_INPUT_FOCUS_CHANGED, .window_id = event->window_id,
        .monotonic_ns = event->monotonic_ns};
    sulfur_pane_input_result result;
    const sulfur_status status = dispatch_pane_input(input_target(root, old), &change, &result);
    change.focused = true;
    const sulfur_status gained = dispatch_pane_input(input_target(root, focus), &change, &result);
    return status == SULFUR_STATUS_SUCCESS ? gained : status;
}

sulfur_status sulfur_pane_focus_input(sulfur_pane *root, sulfur_pane *pane)
{
    if (root == NULL || root->parent != NULL || (pane != NULL &&
        (input_target(root, pane->id) != pane || pane->input == NULL || !sulfur_pane_layout_visible(pane)))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (root->input_state.routing) return SULFUR_STATUS_RESOURCE_BUSY;
    root->input_state.routing = true;
    const sulfur_input_event event = {.window_id = root->window != NULL ? root->window->confirmed.id : 0,
        .monotonic_ns = root->input_state.last_input_ns};
    const sulfur_status status = set_pane_focus(root, pane != NULL ? pane->id : 0, &event);
    root->input_state.routing = false;
    return status;
}

static sulfur_status pane_pointer_target(sulfur_pane *root, double x, double y, sulfur_pane **target)
{
    *target = NULL;
    sulfur_window *window = root->window;
    if (window == NULL || window->default_pane != root) {
        const sulfur_status status = sulfur_pane_resolve_layout(root);
        if (status == SULFUR_STATUS_SUCCESS) *target = pane_at(root, x, y, false);
        return status;
    }
    sulfur_pane *branch = NULL;
    for (size_t i = window->pane_count; i > 0; --i) {
        sulfur_pane *pane = window->panes[i - 1];
        if (pane->parent != NULL || (branch != NULL && pane->stacking_order <= branch->stacking_order)) continue;
        const sulfur_status status = sulfur_pane_resolve_layout(pane);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_pane *candidate = pane_at(pane, x, y, false);
        if (candidate != NULL) {
            branch = pane;
            *target = candidate;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status route_pane_input(sulfur_pane *root, const sulfur_input_event *event, bool *consumed)
{
    sulfur_pane_input_state *state = &root->input_state;
    sulfur_pane *focus = input_target(root, state->focus);
    sulfur_pane *capture = input_target(root, state->capture);
    const sulfur_input_event_kind kind = event->kind;
    const bool lost = kind == SULFUR_INPUT_EVENTS_LOST || (kind == SULFUR_INPUT_FOCUS_CHANGED && !event->focused);
    const bool disconnected = kind == SULFUR_INPUT_DEVICE_DISCONNECTED;
    sulfur_pane_input_result result;
    if (state->focus != 0 && (lost || focus == NULL || focus->input == NULL || !sulfur_pane_layout_visible(focus))) {
        const sulfur_status status = set_pane_focus(root, 0, event);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        focus = NULL;
    }
    if (state->capture != 0 && (lost || capture == NULL || capture->input == NULL ||
        !sulfur_pane_layout_visible(capture) || (disconnected && event->device_id == state->capture_device))) {
        state->capture = 0;
        const sulfur_input_event cancel = {.kind = SULFUR_INPUT_FOCUS_CHANGED, .window_id = event->window_id,
            .monotonic_ns = event->monotonic_ns};
        const sulfur_status status = dispatch_pane_input(capture, &cancel, &result);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    if (lost || disconnected || kind == SULFUR_INPUT_POINTER_LEFT) {
        if (!disconnected || state->pointer_device == event->device_id) {
            state->pointer_known = false;
            if (kind == SULFUR_INPUT_POINTER_LEFT && state->capture != 0) return SULFUR_STATUS_SUCCESS;
            sulfur_pane *hover = input_target(root, state->hover);
            state->hover = 0;
            sulfur_input_event leave = *event;
            leave.kind = SULFUR_INPUT_POINTER_LEFT;
            leave.x = state->x;
            leave.y = state->y;
            return dispatch_pane_input(hover, &leave, &result);
        }
        return SULFUR_STATUS_SUCCESS;
    }

    const bool moving = kind == SULFUR_INPUT_POINTER_MOVED || kind == SULFUR_INPUT_POINTER_ENTERED;
    const bool press = kind == SULFUR_INPUT_BUTTON_PRESSED;
    const bool release = kind == SULFUR_INPUT_BUTTON_RELEASED;
    const bool point = moving || press || release || kind == SULFUR_INPUT_SCROLLED;
    sulfur_input_event routed = *event;
    sulfur_pane *target = focus;
    if (moving) {
        if (!isfinite(event->x) || !isfinite(event->y)) return SULFUR_STATUS_INVALID_ARGUMENT;
        state->x = event->x;
        state->y = event->y;
        state->pointer_device = event->device_id;
        state->pointer_known = true;
    }
    const bool captured = state->capture != 0 && event->device_id == state->capture_device;
    if (point && (captured || (state->pointer_known && event->device_id == state->pointer_device))) {
        routed.x = state->x;
        routed.y = state->y;
        target = captured ? capture : NULL;
        if (!captured) {
            const sulfur_status status = pane_pointer_target(root, routed.x, routed.y, &target);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (moving) {
            const uint64_t hover = target != NULL ? target->id : 0;
            if (hover != state->hover) {
                sulfur_input_event leave = routed;
                leave.kind = SULFUR_INPUT_POINTER_LEFT;
                const sulfur_status status = dispatch_pane_input(input_target(root, state->hover), &leave, &result);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                target = input_target(root, hover);
                state->hover = target != NULL ? hover : 0;
            }
        }
        if (captured && release && state->capture_button == event->control_index) state->capture = 0;
    } else if (point) {
        return SULFUR_STATUS_SUCCESS;
    } else if (kind != SULFUR_INPUT_KEY_PRESSED && kind != SULFUR_INPUT_KEY_RELEASED &&
        kind != SULFUR_INPUT_KEY_REPEATED && kind != SULFUR_INPUT_MODIFIERS_CHANGED &&
        kind != SULFUR_INPUT_TEXT_COMMITTED && kind != SULFUR_INPUT_TEXT_PREEDIT) {
        return SULFUR_STATUS_SUCCESS;
    }
    const uint64_t id = target != NULL ? target->id : 0;
    const sulfur_status status = dispatch_pane_input(target, &routed, &result);
    *consumed = result.consumed || (point && captured) || (press && result.capture);
    if (status == SULFUR_STATUS_SUCCESS && press && (result.consumed || result.capture)) {
        sulfur_pane *pane = input_target(root, id);
        if (pane != NULL && pane->input != NULL && sulfur_pane_layout_visible(pane)) {
            const sulfur_status focused = set_pane_focus(root, id, event);
            if (focused != SULFUR_STATUS_SUCCESS) return focused;
            if (result.capture) {
                state->capture = id;
                state->capture_device = event->device_id;
                state->capture_button = event->control_index;
            }
        }
    }
    return status;
}

sulfur_status sulfur_pane_route_input(sulfur_pane *root, const sulfur_input_event *event, bool *consumed)
{
    if (root == NULL || root->parent != NULL || consumed == NULL || event == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *consumed = false;
    if (root->input_state.routing) return SULFUR_STATUS_RESOURCE_BUSY;
    if (root->window != NULL && event->window_id != root->window->confirmed.id &&
        event->kind != SULFUR_INPUT_DEVICE_DISCONNECTED && event->kind != SULFUR_INPUT_EVENTS_LOST) {
        return SULFUR_STATUS_SUCCESS;
    }
    root->input_state.routing = true;
    root->input_state.last_input_ns = event->monotonic_ns;
    const sulfur_status status = route_pane_input(root, event, consumed);
    root->input_state.routing = false;
    return status;
}

static bool pane_visual_chain_active(const sulfur_pane *pane)
{
    for (const sulfur_pane *cursor = pane; cursor != NULL; cursor = cursor->parent) {
        if (cursor->visual.active) {
            return true;
        }
    }
    return false;
}

static void pane_compose_visual(sulfur_pane_visual *out, sulfur_pane_visual local)
{
    if (!local.active) {
        return;
    }
    out->offset_x += local.offset_x;
    out->offset_y += local.offset_y;
    out->scale_x *= local.scale_x;
    out->scale_y *= local.scale_y;
    out->rotation += local.rotation;
    out->opacity *= local.opacity;
    out->tint.red *= local.tint.red;
    out->tint.green *= local.tint.green;
    out->tint.blue *= local.tint.blue;
    out->tint.alpha *= local.tint.alpha;
    out->clip.left += local.clip.left;
    out->clip.right += local.clip.right;
    out->clip.top += local.clip.top;
    out->clip.bottom += local.clip.bottom;
    out->pivot_x = local.pivot_x;
    out->pivot_y = local.pivot_y;
    out->active = true;
}

static sulfur_pane_visual pane_accumulated_visual(const sulfur_pane *pane)
{
    sulfur_pane_visual visual = {
        .scale_x = 1.0, .scale_y = 1.0, .pivot_x = 0.5, .pivot_y = 0.5, .opacity = 1.0,
        .tint = {1.0f, 1.0f, 1.0f, 1.0f},
    };
    const sulfur_pane *chain[64];
    size_t count = 0U;
    for (const sulfur_pane *cursor = pane; cursor != NULL && count < 64U; cursor = cursor->parent) {
        chain[count++] = cursor;
    }
    while (count > 0U) {
        pane_compose_visual(&visual, chain[--count]->visual);
    }
    return visual;
}

static sulfur_status pane_render_layout_body(sulfur_pane *pane, sulfur_graphics_target *target,
    bool local, bool apply_content_clip);

sulfur_status sulfur_pane_render_layout(sulfur_pane *pane, sulfur_graphics_target *target,
    bool local, bool apply_content_clip)
{
    if (!pane_visual_chain_active(pane)) {
        return pane_render_layout_body(pane, target, local, apply_content_clip);
    }
    sulfur_pane_visual visual = pane_accumulated_visual(pane);
    sulfur_mat4f previous;
    float modulate[4];
    sulfur_status status = sulfur_graphics_get_mapping(target, &previous);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_graphics_get_modulation(target, modulate);
    status = sulfur_graphics_push_state(target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_mat4f transform = sulfur_mat4f_identity();
    const sulfur_pane *chain[64];
    size_t count = 0U;
    for (const sulfur_pane *cursor = pane; cursor != NULL && count < 64U; cursor = cursor->parent) {
        chain[count++] = cursor;
    }
    while (count > 0U) {
        const sulfur_pane *node = chain[--count];
        if (!node->visual.active) {
            continue;
        }
        sulfur_layout_rect outer = node->layout_outer;
        double px = outer.x + node->visual.pivot_x * outer.width;
        double py = outer.y + node->visual.pivot_y * outer.height;
        sulfur_mat4f local = sulfur_transform_translation_f32(
            (sulfur_vec3f){(float)(px + node->visual.offset_x), (float)(py + node->visual.offset_y), 0.0f});
        if (node->visual.rotation != 0.0) {
            sulfur_mat4f rotation;
            (void)sulfur_transform_rotate_axis_f32((sulfur_vec3f){0.0f, 0.0f, 1.0f},
                (float)node->visual.rotation, &rotation);
            local = sulfur_transform_compose_f32(local, rotation);
        }
        local = sulfur_transform_compose_f32(local, sulfur_transform_scale_f32(
            (sulfur_vec3f){(float)node->visual.scale_x, (float)node->visual.scale_y, 1.0f}));
        local = sulfur_transform_compose_f32(local,
            sulfur_transform_translation_f32((sulfur_vec3f){(float)-px, (float)-py, 0.0f}));
        transform = sulfur_transform_compose_f32(transform, local);
    }
    status = sulfur_graphics_set_mapping(target, sulfur_transform_compose_f32(previous, transform));
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_set_modulation(target, modulate[0] * visual.tint.red, modulate[1] * visual.tint.green,
            modulate[2] * visual.tint.blue, modulate[3] * (float)visual.opacity * visual.tint.alpha);
        status = pane_render_layout_body(pane, target, local, apply_content_clip);
    }
    sulfur_graphics_set_modulation(target, modulate[0], modulate[1], modulate[2], modulate[3]);
    sulfur_status popped = sulfur_graphics_pop_state(target);
    return status == SULFUR_STATUS_SUCCESS ? popped : status;
}

static sulfur_status pane_render_layout_body(sulfur_pane *pane, sulfur_graphics_target *target,
    bool local, bool apply_content_clip)
{
    if (!pane->has_layout) {
        return SULFUR_STATUS_SUCCESS;
    }
    float previous[4];
    sulfur_status status = sulfur_graphics_get_clip_mapped(target, &previous[0], &previous[1],
        &previous[2], &previous[3]);
    bool mapped_clip = status == SULFUR_STATUS_SUCCESS;
    if (!mapped_clip) {
        status = sulfur_graphics_get_clip(target, &previous[0], &previous[1], &previous[2], &previous[3]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_layout_rect outer = pane->layout_outer;
    double offset_x = local ? pane->bounds.x : 0.0;
    double offset_y = local ? pane->bounds.y : 0.0;
    double left = previous[0], top = previous[1];
    double right = left + previous[2], bottom = top + previous[3];
    if (!local) {
        sulfur_layout_rect ancestor = sulfur_pane_layout_clip(pane, false);
        left = fmax(left, ancestor.x);
        top = fmax(top, ancestor.y);
        right = fmin(right, ancestor.x + ancestor.width);
        bottom = fmin(bottom, ancestor.y + ancestor.height);
        if (!sulfur_pane_layout_visible(pane)) {
            right = left;
            bottom = top;
        }
    }
    status = mapped_clip ? sulfur_graphics_set_clip_mapped(target, (float)left, (float)top,
        (float)fmax(0.0, right - left), (float)fmax(0.0, bottom - top)) : SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS &&
        (pane->has_appearance || (pane->decoration_ops != NULL && pane->decoration_ops->render_background != NULL)) &&
        outer.width > 0 && outer.height > 0 && right > left && bottom > top) {
        const sulfur_pane_appearance *appearance = &pane->appearance;
        sulfur_graphics_color background = appearance->background;
        sulfur_graphics_color border = appearance->border;
        background.alpha *= appearance->opacity;
        border.alpha *= appearance->opacity;
        double x = outer.x - offset_x, y = outer.y - offset_y;
        float radius = (float)fmin(appearance->radius, fmin(outer.width, outer.height) * 0.5);
        bool replace_appearance = pane->decoration_ops != NULL &&
            pane->decoration_ops->replaces_appearance != NULL &&
            pane->decoration_ops->replaces_appearance(pane->decoration);
        if (!replace_appearance && pane->appearance_shadow) {
            status = sulfur_graphics_fill_rounded_rect(target, (float)x + 2, (float)y + 4,
                (float)outer.width, (float)outer.height, radius, (sulfur_graphics_color){0, 0, 0, 0.24f});
        }
        if (!replace_appearance && status == SULFUR_STATUS_SUCCESS && background.alpha > 0.0f) {
            status = sulfur_graphics_fill_rounded_rect(target, (float)x, (float)y, (float)outer.width,
                (float)outer.height, radius, background);
        }
        if (status == SULFUR_STATUS_SUCCESS && pane->decoration_ops != NULL &&
            pane->decoration_ops->render_background != NULL) {
            status = pane->decoration_ops->render_background(pane->decoration, target,
                (sulfur_layout_rect){x, y, outer.width, outer.height});
        }
        sulfur_layout_insets sides = pane->layout.border;
        double bl = fmin(sides.left, outer.width);
        double br = fmin(sides.right, outer.width - bl);
        double bt = fmin(sides.top, outer.height);
        double bb = fmin(sides.bottom, outer.height - bt);
        const sulfur_layout_rect boxes[] = {
            {x, y, outer.width, bt},
            {x, y + outer.height - bb, outer.width, bb},
            {x, y + bt, bl, outer.height - bt - bb},
            {x + outer.width - br, y + bt, br, outer.height - bt - bb},
        };
        for (size_t i = 0; !replace_appearance && status == SULFUR_STATUS_SUCCESS && border.alpha > 0.0f &&
            i < sizeof boxes / sizeof boxes[0]; ++i) {
            sulfur_layout_rect b = boxes[i];
            if (b.width > 0 && b.height > 0) {
                status = sulfur_graphics_fill_rect(target, (float)b.x, (float)b.y,
                    (float)b.width, (float)b.height, border);
            }
        }
    }
    if (apply_content_clip && status == SULFUR_STATUS_SUCCESS) {
        if (pane->layout.overflow != SULFUR_LAYOUT_VISIBLE || pane->decoration_clips_content) {
            sulfur_layout_rect content = pane->layout_content;
            left = fmax(left, content.x - offset_x);
            top = fmax(top, content.y - offset_y);
            right = fmin(right, content.x + content.width - offset_x);
            bottom = fmin(bottom, content.y + content.height - offset_y);
        }
        return mapped_clip ? sulfur_graphics_set_clip_mapped(target, (float)left, (float)top,
            (float)fmax(0.0, right - left), (float)fmax(0.0, bottom - top)) : SULFUR_STATUS_SUCCESS;
    }
    sulfur_status restored = mapped_clip ? sulfur_graphics_set_clip_mapped(target, previous[0], previous[1],
        previous[2], previous[3]) : SULFUR_STATUS_SUCCESS;
    return status == SULFUR_STATUS_SUCCESS ? restored : status;
}

sulfur_status sulfur_pane_draw_background(sulfur_pane *pane, sulfur_graphics_target *target)
{
    if (pane == NULL || target == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_pane_resolve_layout(pane);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_pane_render_layout(pane, target, false, false) : status;
}


bool sulfur_pane_decoration_recorded(const sulfur_pane *pane, const sulfur_graphics_target *target)
{
    if (pane->virtual_target != NULL || target->active_pane == pane || pane->buffer_target == target) {
        return true;
    }
    for (const sulfur_pane *parent = pane->parent; parent != NULL; parent = parent->parent) {
        if (parent->virtual_target != NULL) {
            return true;
        }
    }
    for (size_t i = 0U; i < target->pane_segment_count; ++i) {
        size_t index = target->pane_segments[i].pane_index;
        if (pane->window != NULL && index < pane->window->pane_count && pane->window->panes[index] == pane) {
            return true;
        }
    }
    return false;
}

static sulfur_status render_pane_decoration(sulfur_pane *pane, sulfur_graphics_target *target,
    double scale, double offset_x, double offset_y)
{
    if (pane->decoration_ops == NULL || !sulfur_pane_layout_visible(pane)) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_layout_rect clip = sulfur_pane_decoration_clip(pane);
    float previous[4], pane_clip[4];
    sulfur_mat4f mapping;
    sulfur_status status = sulfur_graphics_get_clip_mapped(target, previous, previous + 1, previous + 2, previous + 3);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_graphics_get_mapping(target, &mapping);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    memcpy(pane_clip, target->pane_clip, sizeof pane_clip);
    if (target->active_pane != NULL) {
        /* The decoration clip is in layout coordinates; the pane clip is in target pixels. */
        const double x0 = mapping.m[0] * clip.x + mapping.m[3], x1 = mapping.m[0] * (clip.x + clip.width) + mapping.m[3];
        const double y0 = mapping.m[5] * clip.y + mapping.m[7], y1 = mapping.m[5] * (clip.y + clip.height) + mapping.m[7];
        target->pane_clip[0] = (float)(fmin(x0, x1) * target->scale);
        target->pane_clip[1] = (float)(fmin(y0, y1) * target->scale);
        target->pane_clip[2] = (float)(fmax(x0, x1) * target->scale);
        target->pane_clip[3] = (float)(fmax(y0, y1) * target->scale);
    }
    status = sulfur_graphics_set_clip_mapped(target, (float)(clip.x - offset_x),
        (float)(clip.y - offset_y), (float)clip.width, (float)clip.height);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = pane->decoration_ops->render(pane->decoration, target, scale, offset_x, offset_y);
    }
    memcpy(target->pane_clip, pane_clip, sizeof pane_clip);
    sulfur_status restored = sulfur_graphics_set_mapping(target, mapping);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = restored;
    }
    restored = sulfur_graphics_set_clip_mapped(target, previous[0], previous[1], previous[2], previous[3]);
    return status == SULFUR_STATUS_SUCCESS ? restored : status;
}

static sulfur_status render_virtual_decorations(sulfur_pane *pane, sulfur_graphics_target *target, double scale)
{
    if (!sulfur_pane_layout_visible(pane)) {
        return SULFUR_STATUS_SUCCESS;
    }
    for (size_t i = 0U; i < pane->child_count; ++i) {
        sulfur_pane *child = pane->children[i].child.pane;
        if (child != NULL) {
            sulfur_status status = render_virtual_decorations(child, target, scale);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    return render_pane_decoration(pane, target, scale, 0.0, 0.0);
}

sulfur_status sulfur_pane_render_decoration(sulfur_pane *pane, sulfur_graphics_target *target, double scale)
{
    return pane->virtual_target == target ? render_virtual_decorations(pane, target, scale)
        : render_pane_decoration(pane, target, scale, pane->bounds.x, pane->bounds.y);
}

static void wayland_invalidate_pane(void *owner)
{
    (void)sulfur_pane_invalidate(owner);
}

static uint64_t wayland_retention_budget(const sulfur_graphics_context *graphics)
{
    const VkPhysicalDeviceMemoryProperties *memory =
        &graphics->device->memory_properties;
    uint64_t largest = 0U;
    for (uint32_t i = 0U; i < memory->memoryHeapCount; ++i) {
        if ((memory->memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0U &&
            memory->memoryHeaps[i].size > largest) {
            largest = memory->memoryHeaps[i].size;
        }
    }
    if (largest == 0U) {
        for (uint32_t i = 0U; i < memory->memoryHeapCount; ++i) {
            if (memory->memoryHeaps[i].size > largest) {
                largest = memory->memoryHeaps[i].size;
            }
        }
    }
    uint64_t budget = largest / 16U;
    return budget < 64U * 1024U * 1024U ? budget : 64U * 1024U * 1024U;
}

static sulfur_status wayland_pane_select_retention(sulfur_pane *pane,
                                                   bool reuse_requested)
{
    if (pane->buffered) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (pane->mode_pending_redraw && !reuse_requested) {
        return SULFUR_STATUS_SUCCESS;
    }
    pane->reuse_tendency = pane->reuse_tendency * 0.75f +
        (reuse_requested ? 0.25f : 0.0f);
    sulfur_graphics_context *graphics = pane->window->pane_target(pane)->context;
    float preference = pane->retention_override_set ? pane->retention_override
                                                     : graphics->retention_preference;
    bool desired = false;
    if (preference > 0.0f && pane->visible) {
        uint32_t scale = (uint32_t)pane->window->confirmed.display_scale;
        uint64_t budget = wayland_retention_budget(graphics);
        if (scale != 0U && pane->bounds.width != 0U && pane->bounds.height != 0U &&
            pane->bounds.width <= INT32_MAX / scale &&
            pane->bounds.height <= INT32_MAX / scale && budget != 0U) {
            uint64_t estimated = (uint64_t)(pane->bounds.width * scale) *
                                 (pane->bounds.height * scale) * 4U;
            uint64_t other = graphics->retained_pane_bytes - pane->retained_bytes;
            desired = sulfur_window_pane_prefers_buffer(pane, preference,
                estimated, budget, other);
        }
    }
    if (desired == pane->policy_buffered) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = desired ? sulfur_pane_invalidate(pane)
                                   : sulfur_window_pane_release_buffer(pane);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    pane->policy_buffered = desired;
    if (reuse_requested) {
        pane->mode_pending_redraw = true;
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_layout_rect pane_parent_clip(sulfur_pane *pane)
{
    sulfur_layout_rect clip = sulfur_pane_layout_clip(pane, false);
    double left = fmax(pane->bounds.x, clip.x);
    double top = fmax(pane->bounds.y, clip.y);
    double right = fmin((double)pane->bounds.x + pane->bounds.width, clip.x + clip.width);
    double bottom = fmin((double)pane->bounds.y + pane->bounds.height, clip.y + clip.height);
    bool visible = sulfur_pane_layout_visible(pane);
    return (sulfur_layout_rect){left, top, visible ? fmax(0.0, right - left) : 0.0,
        visible ? fmax(0.0, bottom - top) : 0.0};
}

static sulfur_status clip_layout_pane(sulfur_pane *pane, sulfur_graphics_target *target)
{
    if (!pane->has_layout) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_layout_rect clip = pane_parent_clip(pane);
    float x, y, w, h;
    sulfur_status status = sulfur_graphics_get_clip(target, &x, &y, &w, &h);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    double left = fmax(x, clip.x - pane->bounds.x);
    double top = fmax(y, clip.y - pane->bounds.y);
    double right = fmin((double)x + w, clip.x + clip.width - pane->bounds.x);
    double bottom = fmin((double)y + h, clip.y + clip.height - pane->bounds.y);
    status = sulfur_graphics_set_clip(target, (float)left, (float)top,
        (float)fmax(0.0, right - left), (float)fmax(0.0, bottom - top));
    if (status == SULFUR_STATUS_SUCCESS) {
        memcpy(target->pane_clip, target->clip, sizeof(target->pane_clip));
    }
    return status;
}

static sulfur_status wayland_composite_buffered_pane(sulfur_pane *pane)
{
    sulfur_graphics_target *content = pane->window->pane_target(pane);
    sulfur_graphics_texture *texture = NULL;
    sulfur_status status = sulfur_graphics_target_get_texture(pane->buffer_target,
                                                              &texture);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t pane_index = 0U;
    while (pane_index < pane->window->pane_count &&
           pane->window->panes[pane_index] != pane) {
        ++pane_index;
    }
    if (pane_index == pane->window->pane_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    status = sulfur_graphics_pane_begin(content, pane, pane->bounds.x, pane->bounds.y,
        pane->bounds.width, pane->bounds.height, pane->stacking_order,
        pane_index, sulfur_pane_layout_visible(pane));
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = clip_layout_pane(pane, content);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_mapping(content,
            sulfur_transform_scale_f32((sulfur_vec3f){
                (float)pane->bounds.width, (float)pane->bounds.height, 1.0f}));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(content, pane->buffer_quad, texture,
            NULL, SULFUR_GRAPHICS_FILTER_NEAREST,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
    }
    sulfur_status end = sulfur_graphics_pane_end(content, pane);
    return status == SULFUR_STATUS_SUCCESS ? end : status;
}

sulfur_status sulfur_pane_frame_begin(sulfur_pane *pane,
                                      sulfur_graphics_target **target)
{
    if (pane == NULL || target == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *target = NULL;
    ++pane->frame_serial;
    sulfur_status layout = sulfur_pane_resolve_layout(pane);
    if (layout != SULFUR_STATUS_SUCCESS) {
        return layout;
    }
    if (pane->has_layout && (!sulfur_pane_layout_visible(pane) ||
        pane->bounds.width == 0U || pane->bounds.height == 0U)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (pane->virtual_target != NULL) {
        sulfur_status status = sulfur_graphics_begin(pane->virtual_target,
            pane->bounds.width, pane->bounds.height, 1U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_render_layout(pane, pane->virtual_target, true, true);
            if (status == SULFUR_STATUS_SUCCESS) {
                *target = pane->virtual_target;
            } else {
                sulfur_graphics_target_cancel_frame(pane->virtual_target);
            }
        }
        return status;
    }
    if (pane->window == NULL || pane->window->pane_target == NULL || pane->window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_target *window_target = pane->window->pane_target(pane);
    if (window_target == NULL || !window_target->frame_active) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (window_target->active_pane != NULL) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status selection = wayland_pane_select_retention(pane, false);
    if (selection != SULFUR_STATUS_SUCCESS) {
        return selection;
    }
    if (pane->buffered || pane->policy_buffered) {
        sulfur_graphics_target *content = pane->window->pane_target(pane);
        uint32_t scale = (uint32_t)pane->window->confirmed.display_scale;
        if (content == NULL || !content->frame_active ||
            content->active_pane != NULL || scale == 0U ||
            pane->bounds.width == 0U || pane->bounds.height == 0U ||
            (uint64_t)pane->bounds.width * scale > INT32_MAX ||
            (uint64_t)pane->bounds.height * scale > INT32_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (pane->buffer_target == NULL) {
            sulfur_graphics_context *graphics = content->context;
            status = sulfur_graphics_offscreen_target_create(graphics,
                pane->bounds.width * scale, pane->bounds.height * scale,
                &pane->buffer_target);
            const float positions[] = {0.0f, 0.0f, 1.0f, 0.0f,
                                       1.0f, 1.0f, 0.0f, 1.0f};
            const float texcoords[] = {0.0f, 0.0f, 1.0f, 0.0f,
                                       1.0f, 1.0f, 0.0f, 1.0f};
            const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
            const sulfur_graphics_geometry_description desc = {
                .positions = positions, .position_components = 2U,
                .vertex_count = 4U, .texcoords = texcoords,
                .indices = indices, .index_count = 6U,
                .topology = SULFUR_GRAPHICS_TRIANGLES,
            };
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_geometry_create(graphics, &desc,
                                                         &pane->buffer_quad);
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                sulfur_graphics_target_destroy(pane->buffer_target);
                pane->buffer_target = NULL;
                return status;
            }
        }
        (void)sulfur_pane_invalidate(pane);
        status = sulfur_graphics_target_resize(pane->buffer_target,
            pane->bounds.width * scale, pane->bounds.height * scale);
        sulfur_graphics_context *graphics = content->context;
        graphics->retained_pane_bytes -= pane->retained_bytes;
        pane->retained_bytes = pane->buffer_target->offscreen_texture != NULL
            ? pane->buffer_target->offscreen_texture->allocated_size : 0U;
        graphics->retained_pane_bytes += pane->retained_bytes;
        if (status == SULFUR_STATUS_SUCCESS && !pane->buffered &&
            graphics->retained_pane_bytes > wayland_retention_budget(graphics)) {
            status = sulfur_window_pane_release_buffer(pane);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            pane->policy_buffered = false;
            goto direct_pane;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_begin(pane->buffer_target,
                pane->bounds.width, pane->bounds.height, (float)scale);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_render_layout(pane, pane->buffer_target, true, true);
            if (status == SULFUR_STATUS_SUCCESS) {
                *target = pane->buffer_target;
                pane->mode_pending_redraw = false;
            } else {
                sulfur_graphics_target_cancel_frame(pane->buffer_target);
            }
        }
        return status;
    }
direct_pane:
    sulfur_window *window = pane->window;
    size_t pane_index = 0U;
    while (pane_index < window->pane_count && window->panes[pane_index] != pane) {
        ++pane_index;
    }
    if (pane_index == window->pane_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_target *content = pane->window->pane_target(pane);
    sulfur_status status = sulfur_graphics_pane_begin(content, pane,
        pane->bounds.x, pane->bounds.y, pane->bounds.width, pane->bounds.height,
        pane->stacking_order, pane_index, sulfur_pane_layout_visible(pane));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = clip_layout_pane(pane, content);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_render_layout(pane, content, true, true);
            if (status == SULFUR_STATUS_SUCCESS && pane->has_layout) {
                memcpy(content->pane_clip, content->clip, sizeof(content->pane_clip));
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            *target = content;
            pane->mode_pending_redraw = false;
        } else {
            (void)sulfur_graphics_pane_end(content, pane);
        }
    }
    return status;
}

sulfur_status sulfur_window_record_empty_frame(sulfur_graphics_target *target)
{
    if (!target->frame_active || target->primitive_count != 0U || target->draw_count != 0U ||
        target->pane_segment_count != 0U || target->active_pane != NULL || target->state_count != 0U ||
        target->width == 0U || target->height == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    return sulfur_graphics_clear(target, (sulfur_graphics_color){0});
}

sulfur_status sulfur_pane_frame_end(sulfur_pane *pane)
{
    if (pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pane->virtual_target != NULL) {
        sulfur_status decoration = sulfur_pane_render_decoration(pane, pane->virtual_target, 1.0);
        (void)sulfur_pane_invalidate(pane);
        sulfur_status watch = sulfur_window_record_empty_frame(pane->virtual_target);
        if (watch == SULFUR_STATUS_SUCCESS) {
            watch = sulfur_graphics_watch_draw_textures(pane->virtual_target, 0U,
                &pane->watchers, pane, wayland_invalidate_pane);
        }
        sulfur_status end = sulfur_graphics_end(pane->virtual_target);
        if (decoration == SULFUR_STATUS_SUCCESS) {
            decoration = end == SULFUR_STATUS_SUCCESS ? watch : end;
        }
        if (decoration != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_pane_invalidate(pane);
            return decoration;
        }
        pane->cache_valid = true;
        ++pane->render_count;
        return SULFUR_STATUS_SUCCESS;
    }
    if (pane->window == NULL || pane->window->pane_target == NULL || pane->window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (pane->buffered || pane->policy_buffered) {
        if (pane->buffer_target == NULL || !pane->buffer_target->frame_active) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_status decoration = sulfur_pane_render_decoration(pane, pane->buffer_target,
            pane->window->confirmed.display_scale);
        if (decoration == SULFUR_STATUS_SUCCESS) {
            decoration = sulfur_window_record_empty_frame(pane->buffer_target);
        }
        if (decoration != SULFUR_STATUS_SUCCESS) {
            sulfur_graphics_target_cancel_frame(pane->buffer_target);
            return decoration;
        }
        uint64_t cost = pane->buffer_target->primitive_count +
            pane->buffer_target->draw_count * 8U +
            pane->buffer_target->edge_count / 16U;
        pane->last_content_cost = cost > UINT32_MAX ? UINT32_MAX : (uint32_t)cost;
        sulfur_status watch = sulfur_graphics_watch_draw_textures(
            pane->buffer_target, 0U, &pane->watchers, pane, wayland_invalidate_pane);
        sulfur_status status = sulfur_graphics_end(pane->buffer_target);
        if (status != SULFUR_STATUS_SUCCESS || watch != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_pane_invalidate(pane);
            return status == SULFUR_STATUS_SUCCESS ? watch : status;
        }
        pane->cache_valid = true;
        pane->cache_width = pane->bounds.width;
        pane->cache_height = pane->bounds.height;
        pane->cache_scale = (uint32_t)pane->window->confirmed.display_scale;
        ++pane->render_count;
        return wayland_composite_buffered_pane(pane);
    }
    sulfur_graphics_target *content = pane->window->pane_target(pane);
    sulfur_status decoration = content != NULL && content->active_pane == pane
        ? sulfur_pane_render_decoration(pane, content, pane->window->confirmed.display_scale)
        : SULFUR_STATUS_SUCCESS;
    sulfur_status status = sulfur_graphics_pane_end(content, pane);
    if (decoration != SULFUR_STATUS_SUCCESS) {
        (void)sulfur_pane_invalidate(pane);
        return decoration;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const struct sulfur_graphics_pane_segment *segment =
        &content->pane_segments[content->pane_segment_count - 1U];
    uint64_t cost = segment->primitive_end - segment->primitive_start +
        (segment->draw_end - segment->draw_start) * 8U +
        (segment->edge_end - segment->edge_start) / 16U;
    pane->last_content_cost = cost > UINT32_MAX ? UINT32_MAX : (uint32_t)cost;
    struct sulfur_graphics_pane_cache *cache = NULL;
    status = sulfur_graphics_pane_cache_capture(content, &cache);
    (void)sulfur_pane_invalidate(pane);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (cache == NULL) {
        if (pane->visible) {
            ++pane->render_count;
        }
        return SULFUR_STATUS_SUCCESS;
    }
    pane->direct_cache = cache;
    if (pane->has_layout) {
        pane->cached_layout_clip = pane_parent_clip(pane);
    }
    status = sulfur_graphics_watch_draw_textures(content, segment->draw_start,
        &pane->watchers, pane, wayland_invalidate_pane);
    if (status != SULFUR_STATUS_SUCCESS) {
        (void)sulfur_pane_invalidate(pane);
        return status;
    }
    pane->cache_valid = true;
    pane->cache_width = pane->bounds.width;
    pane->cache_height = pane->bounds.height;
    pane->cache_scale = (uint32_t)pane->window->confirmed.display_scale;
    if (pane->visible) {
        ++pane->render_count;
    }
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_pane_frame_cancel(sulfur_pane *pane)
{
    if (pane->virtual_target != NULL) {
        sulfur_graphics_target_cancel_frame(pane->virtual_target);
    } else if (pane->buffer_target != NULL && pane->buffer_target->frame_active) {
        sulfur_graphics_target_cancel_frame(pane->buffer_target);
    } else {
        (void)sulfur_pane_frame_end(pane);
    }
    (void)sulfur_pane_invalidate(pane);
}

sulfur_status sulfur_pane_frame_reuse(sulfur_pane *pane)
{
    if (pane != NULL && pane->virtual_target != NULL) {
        if (pane->virtual_target->frame_active) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (!pane->cache_valid) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
        ++pane->reuse_count;
        return SULFUR_STATUS_SUCCESS;
    }
    if (pane == NULL || pane->window == NULL || pane->window->pane_target == NULL || pane->window->native == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_target *content = pane->window->pane_target(pane);
    uint32_t scale = (uint32_t)pane->window->confirmed.display_scale;
    if (content == NULL || !content->frame_active || content->active_pane != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status selection = wayland_pane_select_retention(pane, true);
    if (selection != SULFUR_STATUS_SUCCESS) {
        return selection;
    }
    if (!pane->cache_valid || pane->cache_width != pane->bounds.width ||
        pane->cache_height != pane->bounds.height || pane->cache_scale != scale) {
        (void)sulfur_pane_invalidate(pane);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (!pane->buffered && !pane->policy_buffered &&
        (pane->direct_cache == NULL ||
        pane->direct_cache->frame_width != content->width ||
        pane->direct_cache->frame_height != content->height)) {
        (void)sulfur_pane_invalidate(pane);
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (pane->has_layout && !pane->buffered && !pane->policy_buffered) {
        sulfur_layout_rect clip = pane_parent_clip(pane);
        sulfur_layout_rect cached = pane->cached_layout_clip;
        if (clip.x != cached.x || clip.y != cached.y || clip.width != cached.width || clip.height != cached.height) {
            (void)sulfur_pane_invalidate(pane);
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    sulfur_status status;
    if (pane->buffered || pane->policy_buffered) {
        status = wayland_composite_buffered_pane(pane);
    } else {
        size_t pane_index = 0U;
        while (pane_index < pane->window->pane_count &&
               pane->window->panes[pane_index] != pane) {
            ++pane_index;
        }
        if (pane_index == pane->window->pane_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        status = sulfur_graphics_pane_begin(content, pane, pane->bounds.x,
            pane->bounds.y, pane->bounds.width, pane->bounds.height,
            pane->stacking_order, pane_index, sulfur_pane_layout_visible(pane));
        if (status == SULFUR_STATUS_SUCCESS) {
            status = clip_layout_pane(pane, content);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_pane_cache_replay(content, pane->direct_cache);
            }
            sulfur_status end = sulfur_graphics_pane_end(content, pane);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = end;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        ++pane->reuse_count;
        if (!pane->buffered && !pane->policy_buffered && pane->visible) {
            ++pane->render_count;
        }
    }
    return status;
}
