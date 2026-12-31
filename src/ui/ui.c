#define _POSIX_C_SOURCE 200809L

#include "platform/platform_internal.h"
#include "ui/ui_internal.h"

#include "input/input_codes.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

const sulfur_event_type sulfur_ui_event_type = {.size = sizeof(sulfur_ui_event)};

uint64_t sulfur_ui_monotonic_ns(void)
{
    struct timespec now;
    if (sulfur_monotonic_time(&now) != 0) {
        return 0U;
    }
    return (uint64_t)now.tv_sec * 1000000000U + (uint64_t)now.tv_nsec;
}

void sulfur_ui_mark_dirty(sulfur_ui_context *context)
{
    context->dirty = true;
    context->notification_pending = true;
    ++context->revision;
}

void sulfur_ui_mark_clean(sulfur_ui_context *context)
{
    context->dirty = false;
    sulfur_pane_changes_observed();
}

void sulfur_ui_pane_changed(sulfur_ui_context *context, bool notify)
{
    if (notify) {
        sulfur_ui_notify_dirty(context);
    } else {
        sulfur_ui_mark_dirty(context);
    }
}

void sulfur_ui_notify_dirty(sulfur_ui_context *context)
{
    if (context->operation_depth != 0U) {
        return;
    }
    while (context->retired_controls != NULL) {
        sulfur_ui_control *control = context->retired_controls;
        context->retired_controls = control->retired_next;
        if (control->ops->destroy != NULL) {
            control->ops->destroy(control);
        }
        sulfur_image_destroy(control->hit_mask);
        free(control->hit_element_id);
        free(control->accessible_name);
        free(control->description);
        free(control);
    }
    if (context->notification_pending) {
        context->notification_pending = false;
        if (context->config.invalidate != NULL) {
            context->config.invalidate(context->config.invalidate_user);
        }
    }
}

sulfur_status sulfur_ui_queue(sulfur_ui_context *context,
    const sulfur_ui_control *control, sulfur_ui_event_kind kind,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_event event = {
        .context_id = context->config.context_id,
        .control_id = control->id,
        .kind = kind,
        .source = source,
        .monotonic_ns = timestamp,
    };
    return sulfur_event_enqueue(context->config.events, &sulfur_ui_event_type,
                                &event);
}

static int compare_controls(const void *left, const void *right)
{
    const sulfur_ui_control *a = *(sulfur_ui_control *const *)left;
    const sulfur_ui_control *b = *(sulfur_ui_control *const *)right;
    const sulfur_ui_control *root_a = a, *root_b = b;
    size_t depth_a = 0U, depth_b = 0U;
    while (root_a->viewport_owner != NULL) {
        root_a = root_a->viewport_owner;
        ++depth_a;
    }
    while (root_b->viewport_owner != NULL) {
        root_b = root_b->viewport_owner;
        ++depth_b;
    }
    if (root_a != root_b) {
        a = root_a;
        b = root_b;
    } else {
        while (depth_a > depth_b) {
            a = a->viewport_owner;
            --depth_a;
            if (a == b) return 1;
        }
        while (depth_b > depth_a) {
            b = b->viewport_owner;
            --depth_b;
            if (b == a) return -1;
        }
        while (a->viewport_owner != b->viewport_owner) {
            a = a->viewport_owner;
            b = b->viewport_owner;
        }
    }
    if (a->stacking != b->stacking) {
        return a->stacking < b->stacking ? -1 : 1;
    }
    return a->id < b->id ? -1 : a->id > b->id;
}

void sulfur_ui_resort(sulfur_ui_context *context)
{
    qsort(context->controls, context->control_count, sizeof(*context->controls),
          compare_controls);
    ++context->control_revision;
}

sulfur_status sulfur_ui_control_register(sulfur_ui_context *context, sulfur_ui_control *control,
    const sulfur_ui_control_ops *ops, sulfur_ui_role role, sulfur_ui_rect bounds)
{
    if (context->next_control_id == UINT64_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (context->control_count == context->control_capacity) {
        size_t capacity = context->control_capacity == 0U ? 8U : context->control_capacity * 2U;
        if (capacity < context->control_capacity ||
            capacity > SIZE_MAX / sizeof(*context->controls)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_ui_control **grown = realloc(context->controls, capacity * sizeof(*grown));
        if (grown == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        context->controls = grown;
        context->control_capacity = capacity;
    }
    bool interactive = ops->interact != NULL || ops->input != NULL;
    *control = (sulfur_ui_control){
        .context = context,
        .ops = ops,
        .role = role,
        .id = context->next_control_id++,
        .bounds = bounds,
        .enabled = true,
        .visible = true,
        .focusable = interactive,
        .hit_testable = interactive,
        .accepts_input = interactive,
        .animation = sulfur_ui_animation_pose_identity(),
    };
    size_t position = context->control_count;
    while (position > 0U && context->controls[position - 1U]->stacking > control->stacking) {
        context->controls[position] = context->controls[position - 1U];
        --position;
    }
    context->controls[position] = control;
    ++context->control_count;
    ++context->control_revision;
    sulfur_ui_mark_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_control_destroy(sulfur_ui_control *control)
{
    if (control == NULL || control->destroying) {
        return;
    }
    control->destroying = true;
    sulfur_ui_context *context = control->context;
    ++context->operation_depth;
    (void)sulfur_ui_control_cancel(control, 0U);
    if (context->focused == control) {
        (void)sulfur_ui_focus_control(context, NULL, false);
    }
    if (context->hovered == control) {
        context->hovered = NULL;
    }
    sulfur_ui_selection_unlink(control);
    sulfur_pane_detach_control(control->layout_parent, control);
    sulfur_ui_animation_control_destroyed(control);
    sulfur_ui_modal_control_destroyed(context, control);
    for (size_t i = context->control_count; i > 0U; --i) {
        if (context->controls[i - 1U] == control) {
            memmove(&context->controls[i - 1U], &context->controls[i],
                (context->control_count - i) * sizeof(*context->controls));
            --context->control_count;
            break;
        }
    }
    control->retired_next = context->retired_controls;
    context->retired_controls = control;
    ++context->control_revision;
    --context->operation_depth;
    sulfur_ui_mark_dirty(context);
    sulfur_ui_notify_dirty(context);
}

static sulfur_event_flow input_handler(const void *payload, void *user)
{
    sulfur_ui_context *context = user;
    bool handled = false;
    context->last_error = sulfur_ui_handle_input(context, payload, &handled);
    return handled ? SULFUR_EVENT_STOP : SULFUR_EVENT_CONTINUE;
}

/* Resolves the logical size and the logical-to-region transform for the presentation region. */
static void update_presentation(sulfur_ui_context *context)
{
    const double width = context->present_width, height = context->present_height;
    double logical_width = width, logical_height = height, scale_x = 1.0, scale_y = 1.0;
    if (context->scaling_enabled) {
        const double reference_width = context->scaling.reference_width;
        const double reference_height = context->scaling.reference_height;
        logical_width = reference_width;
        logical_height = reference_height;
        switch (context->scaling.mode) {
        case SULFUR_UI_SCALE_FIXED:
            break;
        case SULFUR_UI_SCALE_STRETCH:
            scale_x = width / reference_width;
            scale_y = height / reference_height;
            break;
        case SULFUR_UI_SCALE_FIT:
            scale_x = scale_y = fmin(width / reference_width, height / reference_height);
            break;
        case SULFUR_UI_SCALE_FILL:
            scale_x = scale_y = fmax(width / reference_width, height / reference_height);
            break;
        case SULFUR_UI_SCALE_WIDTH:
            scale_x = scale_y = width / reference_width;
            logical_height = height / scale_y;
            break;
        case SULFUR_UI_SCALE_HEIGHT:
            scale_x = scale_y = height / reference_height;
            logical_width = width / scale_x;
            break;
        }
    }
    context->config.width = logical_width;
    context->config.height = logical_height;
    context->logical_scale_x = scale_x;
    context->logical_scale_y = scale_y;
    context->logical_offset_x = (width - logical_width * scale_x) * 0.5;
    context->logical_offset_y = (height - logical_height * scale_y) * 0.5;
}

static void presentation_changed(sulfur_ui_context *context)
{
    update_presentation(context);
    for (size_t i = 0; i < context->modal_count; ++i) {
        if (context->modals[i]->open && context->modals[i]->layout_pane != NULL) {
            sulfur_pane_layout_dirty(context->modals[i]->layout_pane);
        }
    }
    for (size_t i = 0U; i < context->control_count; ++i) {
        context->controls[i]->layout_measure_valid = false;
    }
}

sulfur_status sulfur_ui_set_scaling(sulfur_ui_context *context, const sulfur_ui_scaling *scaling)
{
    if (context == NULL || (scaling != NULL && (!isfinite(scaling->reference_width) ||
        !isfinite(scaling->reference_height) || scaling->reference_width <= 0.0 ||
        scaling->reference_height <= 0.0 || scaling->mode < SULFUR_UI_SCALE_FIXED ||
        scaling->mode > SULFUR_UI_SCALE_HEIGHT))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->scaling_enabled == (scaling != NULL) && (scaling == NULL ||
        (context->scaling.reference_width == scaling->reference_width &&
        context->scaling.reference_height == scaling->reference_height && context->scaling.mode == scaling->mode))) {
        return SULFUR_STATUS_SUCCESS;
    }
    context->scaling_enabled = scaling != NULL;
    if (scaling != NULL) {
        context->scaling = *scaling;
    }
    ++context->operation_depth;
    presentation_changed(context);
    --context->operation_depth;
    sulfur_ui_mark_dirty(context);
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_get_presentation(const sulfur_ui_context *context,
    sulfur_ui_presentation *presentation)
{
    if (context == NULL || presentation == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *presentation = (sulfur_ui_presentation){context->config.width, context->config.height,
        context->logical_scale_x, context->logical_scale_y, context->logical_offset_x, context->logical_offset_y};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_to_logical(const sulfur_ui_context *context, double x, double y,
    double *logical_x, double *logical_y)
{
    if (context == NULL || logical_x == NULL || logical_y == NULL || !isfinite(x) || !isfinite(y)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *logical_x = (x - context->config.origin_x - context->logical_offset_x) / context->logical_scale_x;
    *logical_y = (y - context->config.origin_y - context->logical_offset_y) / context->logical_scale_y;
    return SULFUR_STATUS_SUCCESS;
}

static const float default_hidden_opacity = 0.35f;

sulfur_status sulfur_ui_set_preview_options(sulfur_ui_context *context,
    const sulfur_ui_preview_options *options)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_preview_options next = {
        .hidden_opacity = default_hidden_opacity,
    };
    if (options != NULL) {
        if (!isfinite(options->hidden_opacity) ||
            options->hidden_opacity < 0.0f || options->hidden_opacity > 1.0f) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        next.show_hidden = options->show_hidden;
        next.hit_test_disabled = options->hit_test_disabled;
        next.hidden_opacity = options->hidden_opacity == 0.0f
            ? default_hidden_opacity : options->hidden_opacity;
    }
    bool visibility_changed = context->preview.show_hidden != next.show_hidden;
    bool opacity_changed = context->preview.hidden_opacity != next.hidden_opacity;
    if (!visibility_changed && !opacity_changed &&
        context->preview.hit_test_disabled == next.hit_test_disabled) {
        return SULFUR_STATUS_SUCCESS;
    }
    context->preview = next;
    if (visibility_changed) {
        for (size_t i = 0U; i < context->modal_count; ++i) {
            if (context->modals[i]->open && context->modals[i]->layout_pane != NULL) {
                sulfur_pane_layout_dirty(context->modals[i]->layout_pane);
            }
        }
        for (size_t i = 0U; i < context->control_count; ++i) {
            sulfur_ui_control *control = context->controls[i];
            control->layout_measure_valid = false;
            if (control->layout_parent != NULL) {
                sulfur_pane_layout_dirty(control->layout_parent);
            }
        }
    }
    if (visibility_changed || (context->preview.show_hidden && opacity_changed)) {
        sulfur_ui_mark_dirty(context);
        sulfur_ui_notify_dirty(context);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_get_preview_options(const sulfur_ui_context *context,
    sulfur_ui_preview_options *options)
{
    if (context == NULL || options == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *options = context->preview;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_context_create(const sulfur_ui_configuration *config,
                                        sulfur_ui_context **context)
{
    if (context == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *context = NULL;
    if (config == NULL || config->events == NULL || config->context_id == 0U ||
        !isfinite(config->origin_x) || !isfinite(config->origin_y) ||
        !isfinite(config->width) || !isfinite(config->height) ||
        config->width <= 0.0 || config->height <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_context *created = calloc(1U, sizeof(*created));
    if (created == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    created->config = *config;
    created->theme = SULFUR_UI_THEME_LIGHT;
    created->animations_enabled = true;
    created->animation_time_scale = 1.0;
    created->preview.hidden_opacity = default_hidden_opacity;
    created->next_control_id = 1U;
    created->next_group_id = 1U;
    created->next_modal_id = 1U;
    created->dirty = true;
    created->revision = 1U;
    created->present_width = config->width;
    created->present_height = config->height;
    update_presentation(created);
    if (created->config.bindings.primary_button == 0U) created->config.bindings.primary_button = 272U;
    if (created->config.bindings.tab == 0U) created->config.bindings.tab = 15U;
    if (created->config.bindings.shift_left == 0U) created->config.bindings.shift_left = 42U;
    if (created->config.bindings.shift_right == 0U) created->config.bindings.shift_right = 54U;
    if (created->config.bindings.space == 0U) created->config.bindings.space = 57U;
    if (created->config.bindings.enter == 0U) created->config.bindings.enter = 28U;
    if (created->config.bindings.escape == 0U) created->config.bindings.escape = 1U;
    if (created->config.bindings.left == 0U) created->config.bindings.left = 105U;
    if (created->config.bindings.right == 0U) created->config.bindings.right = 106U;
    if (created->config.bindings.up == 0U) created->config.bindings.up = 103U;
    if (created->config.bindings.down == 0U) created->config.bindings.down = 108U;
    if (created->config.bindings.home == 0U) created->config.bindings.home = 102U;
    if (created->config.bindings.end == 0U) created->config.bindings.end = 107U;
    if (created->config.bindings.page_up == 0U) created->config.bindings.page_up = 104U;
    if (created->config.bindings.page_down == 0U) created->config.bindings.page_down = 109U;
    if (created->config.bindings.controller_selection_next == 0U) {
        created->config.bindings.controller_selection_next = BTN_DPAD_RIGHT;
    }
    if (created->config.bindings.controller_selection_previous == 0U) {
        created->config.bindings.controller_selection_previous = BTN_DPAD_LEFT;
    }
    if (created->config.input != NULL) {
        sulfur_status status = sulfur_event_on(config->events,
            &sulfur_input_event_type, config->input_priority,
            input_handler, created, &created->subscription);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(created);
            return status;
        }
    }
    *context = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_context_destroy(sulfur_ui_context *context)
{
    if (context == NULL) return;
    if (context->subscription != 0U) {
        (void)sulfur_event_off(context->config.events, context->subscription);
    }
    context->config.invalidate = NULL;
    sulfur_ui_pane_links_destroy(context);
    while (context->datetime_selectors != NULL) {
        sulfur_ui_datetime_selector_destroy(context->datetime_selectors);
    }
    sulfur_ui_dropdown_context_destroy(context);
    sulfur_ui_pane_decorations_destroy(context);
    sulfur_ui_selection_context_destroy(context);
    sulfur_ui_modal_context_destroy(context);
    while (context->control_count != 0U) {
        sulfur_ui_control *control = context->controls[context->control_count - 1U];
        while (control->viewport_owner != NULL) control = control->viewport_owner;
        sulfur_ui_control_destroy(control);
    }
    free(context->controls);
    sulfur_ui_animation_context_destroy(context);
    sulfur_graphics_geometry_release(context->quad);
    free(context);
}

sulfur_status sulfur_ui_set_region(sulfur_ui_context *context,
    uint64_t window_id, double x, double y, double width, double height)
{
    if (context == NULL || !isfinite(x) || !isfinite(y) || !isfinite(width) ||
        !isfinite(height) || width <= 0.0 || height <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool changed_window = context->config.window_id != window_id;
    if (!changed_window && context->config.origin_x == x && context->config.origin_y == y &&
        context->present_width == width && context->present_height == height) {
        return SULFUR_STATUS_SUCCESS;
    }
    ++context->operation_depth;
    if (changed_window) {
        if (context->capture != NULL) {
            (void)sulfur_ui_control_cancel(context->capture, 0U);
        }
        (void)sulfur_ui_focus_control(context, NULL, false);
        context->pointer_known = false;
        context->hovered = NULL;
        context->shift_down = false;
    }
    context->config.window_id = window_id;
    context->config.origin_x = x;
    context->config.origin_y = y;
    context->present_width = width;
    context->present_height = height;
    presentation_changed(context);
    --context->operation_depth;
    sulfur_ui_mark_dirty(context);
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_set_text_preferences(sulfur_ui_context *context,
    sulfur_graphics_font *const *fonts, size_t count, bool rtl)
{
    if (!context || (!context->config.graphics && count)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (context->config.graphics) {
        sulfur_status status = sulfur_graphics_set_text_preferences(context->config.graphics, fonts, count, rtl);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    context->rtl = rtl;
    ++context->text_revision;
    for (size_t i = 0; i < context->modal_count; ++i)
        sulfur_pane_layout_dirty(context->modals[i]->layout_pane);
    for (size_t i = 0; i < context->control_count; ++i) {
        sulfur_ui_control *control = context->controls[i];
        control->layout_measure_valid = false;
        if (control->layout_parent) sulfur_pane_layout_dirty(control->layout_parent);
    }
    sulfur_ui_mark_dirty(context);
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_set_theme(sulfur_ui_context *context, sulfur_ui_theme theme)
{
    if (context == NULL || (theme != SULFUR_UI_THEME_LIGHT &&
                            theme != SULFUR_UI_THEME_DARK)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    context->theme = theme;
    for (size_t i = 0; context->layout_control_count != 0U && i < context->control_count; ++i) {
        sulfur_ui_control *control = context->controls[i];
        control->layout_measure_valid = false;
        sulfur_pane_layout_dirty(control->layout_parent);
    }
    sulfur_ui_mark_dirty(context);
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_set_graphics(sulfur_ui_context *context,
                                     sulfur_graphics_context *graphics)
{
    if (context == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (context->config.graphics == graphics) return SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < context->control_count; ++i) {
        sulfur_ui_control *control = context->controls[i];
        sulfur_ui_control_release_graphics(control);
        control->layout_measure_valid = false;
        sulfur_pane_layout_dirty(control->layout_parent);
    }
    for (size_t i = 0U; i < context->modal_count; ++i) {
        sulfur_ui_skin_release_texture(&context->modals[i]->skin);
    }
    sulfur_graphics_geometry_release(context->quad);
    context->quad = NULL;
    context->config.graphics = graphics;
    sulfur_ui_mark_dirty(context);
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_ui_is_dirty(const sulfur_ui_context *context)
{
    return context != NULL && context->dirty;
}

void sulfur_ui_clear_dirty(sulfur_ui_context *context)
{
    if (context != NULL) sulfur_ui_mark_clean(context);
}

sulfur_status sulfur_ui_last_error(const sulfur_ui_context *context)
{
    return context == NULL ? SULFUR_STATUS_INVALID_ARGUMENT : context->last_error;
}

sulfur_status sulfur_ui_hit_test_group(sulfur_ui_context *context, const sulfur_ui_modal *modal,
    double x, double y, bool input_only, sulfur_ui_control **control)
{
    uint64_t revision = context->control_revision;
    for (size_t i = context->control_count; i > 0U; --i) {
        sulfur_ui_control *candidate = context->controls[i - 1U];
        double local_x = x, local_y = y;
        sulfur_status mapped = sulfur_ui_animation_unmap_point(candidate, x, y, &local_x, &local_y);
        if (mapped != SULFUR_STATUS_SUCCESS) {
            return mapped;
        }
        if (local_x < candidate->bounds.x - candidate->hit_slop_x ||
            local_y < candidate->bounds.y - candidate->hit_slop_y ||
            sulfur_ui_control_modal(candidate) != modal || (input_only && !candidate->accepts_input)) {
            continue;
        }
        bool inside = false;
        bool allow_hidden = !input_only && context->preview.show_hidden;
        bool allow_disabled = !input_only && context->preview.hit_test_disabled;
        sulfur_status status = sulfur_ui_hit_control(candidate,
            local_x - candidate->bounds.x, local_y - candidate->bounds.y,
            allow_hidden, allow_disabled, &inside);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (inside) {
            *control = candidate;
            return SULFUR_STATUS_SUCCESS;
        }
        if (context->control_revision != revision) {
            revision = context->control_revision;
            i = context->control_count + 1U;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resolve_control_layout(sulfur_ui_context *context)
{
    if (context->layout_control_count != 0U) {
        for (size_t i = 0U; i < context->control_count; ++i) {
            sulfur_ui_control *control = context->controls[i];
            if (control->layout_parent != NULL && sulfur_ui_control_modal(control) == NULL) {
                sulfur_status status = sulfur_pane_resolve_layout(control->layout_parent);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
        }
    }
    for (size_t i = 0U; i < context->control_count; ++i) {
        sulfur_ui_control *control = context->controls[i];
        if (control->ops->prepare_layout != NULL && sulfur_ui_control_preview_visible(control)) {
            uint64_t revision = context->control_revision;
            sulfur_status status = control->ops->prepare_layout(control);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (revision != context->control_revision) i = SIZE_MAX;
        }
    }
    for (size_t i = 0U; i < context->modal_count; ++i) {
        sulfur_ui_modal *modal = context->modals[i];
        if (!modal->open || modal->layout_pane == NULL) {
            continue;
        }
        sulfur_ui_rect was = modal->positioned_anchor;
        sulfur_ui_rect now = modal->anchor == NULL ? was : modal->anchor->bounds;
        bool anchor_moved = modal->dropdown_chain && (now.x != was.x || now.y != was.y ||
            now.width != was.width || now.height != was.height);
        if (modal->layout_pane->layout_dirty || anchor_moved) {
            sulfur_status status = sulfur_ui_modal_reposition(modal);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status localize_interaction(sulfur_ui_control *control, sulfur_ui_interaction *interaction)
{
    double x = interaction->x, y = interaction->y;
    sulfur_status status = sulfur_ui_animation_unmap_point(control, interaction->x, interaction->y, &x, &y);
    if (status == SULFUR_STATUS_SUCCESS) {
        interaction->x = x;
        interaction->y = y;
    }
    return status;
}

static sulfur_status find_hit(sulfur_ui_context *context, double x, double y,
    bool input_only, sulfur_ui_control **control)
{
    *control = NULL;
    if ((x < 0.0 || y < 0.0 || x >= context->config.width || y >= context->config.height) &&
        context->animation_track_count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (context->modal_count != 0U) {
        sulfur_status status = sulfur_ui_modal_context_hit_test(context, x, y, input_only, control);
        if (status != SULFUR_STATUS_SUCCESS || *control != NULL) {
            return status;
        }
        for (size_t i = context->modal_count; i > 0U; --i) {
            const sulfur_ui_modal *modal = context->modals[i - 1U];
            if (modal->open && modal->blocking && !modal->passive) {
                if (modal->keep_owner_focus && modal->owner != NULL &&
                    sulfur_ui_modal_allows_focus(context, modal->owner)) {
                    sulfur_ui_control *owner = modal->owner;
                    bool inside = false;
                    double local_x = x, local_y = y;
                    sulfur_status status = sulfur_ui_animation_unmap_point(owner, x, y, &local_x, &local_y);
                    if (status == SULFUR_STATUS_SUCCESS) {
                        bool allow_hidden = !input_only && context->preview.show_hidden;
                        bool allow_disabled = !input_only && context->preview.hit_test_disabled;
                        status = sulfur_ui_hit_control(owner, local_x - owner->bounds.x,
                            local_y - owner->bounds.y, allow_hidden, allow_disabled, &inside);
                    }
                    if (status == SULFUR_STATUS_SUCCESS && inside) {
                        *control = owner;
                    }
                    return status;
                }
                return SULFUR_STATUS_SUCCESS;
            }
        }
    }
    return sulfur_ui_hit_test_group(context, NULL, x, y, input_only, control);
}

sulfur_status sulfur_ui_hit_test(sulfur_ui_context *context, double x, double y,
                                  sulfur_ui_control **control)
{
    if (context == NULL || control == NULL || !isfinite(x) || !isfinite(y)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    ++context->operation_depth;
    *control = NULL;
    sulfur_status status = resolve_control_layout(context);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = find_hit(context, x, y, false, control);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_control_cancel(sulfur_ui_control *control, uint64_t timestamp)
{
    sulfur_ui_context *context = control->context;
    sulfur_ui_interaction interaction = {
        .kind = SULFUR_UI_INTERACTION_CANCEL,
        .source = SULFUR_UI_SOURCE_KEYBOARD,
        .timestamp = timestamp,
    };
    if (context->capture == control) {
        interaction.source = context->capture_source;
        context->capture = NULL;
    } else if (context->keyboard_active != control) {
        return SULFUR_STATUS_SUCCESS;
    } else {
        interaction.source = context->keyboard_source;
    }
    if (context->keyboard_active == control) {
        context->keyboard_active = NULL;
    }
    bool handled = false;
    return control->ops->interact(control, &interaction, &handled);
}

bool sulfur_ui_can_focus(const sulfur_ui_context *context, const sulfur_ui_control *control)
{
    for (const sulfur_ui_control *owner = control; owner != NULL; owner = owner->viewport_owner) {
        if (!owner->enabled) return false;
    }
    return control->context == context && !control->destroying && sulfur_ui_control_visible(control) &&
        control->focusable && control->accepts_input && sulfur_ui_modal_allows_focus(context, control);
}

void sulfur_ui_scroll_control_into_view(sulfur_ui_control *control)
{
    for (sulfur_pane *p = control->layout_parent; p != NULL; p = p->parent) {
        if (p->layout.overflow != SULFUR_LAYOUT_SCROLL ||
            (p == control->decoration_host && (control->decoration_outside_content || p != control->layout_parent))) {
            continue;
        }
        sulfur_layout_rect content;
        if (sulfur_pane_get_layout_bounds(p, NULL, &content) != SULFUR_STATUS_SUCCESS) {
            continue;
        }
        sulfur_ui_rect bounds = control->bounds;
        double dx = bounds.x < content.x ? bounds.x - content.x :
            fmax(0.0, bounds.x + bounds.width - content.x - content.width);
        double dy = bounds.y < content.y ? bounds.y - content.y :
            fmax(0.0, bounds.y + bounds.height - content.y - content.height);
        (void)sulfur_pane_set_scroll(p, p->scroll.x + dx, p->scroll.y + dy);
    }
}

sulfur_status sulfur_ui_focus_control(sulfur_ui_context *context,
                                      sulfur_ui_control *control, bool visible)
{
    if (context == NULL || (control != NULL && !sulfur_ui_can_focus(context, control))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (context->focused == control) {
        if (control != NULL && control->focus_visible != visible) {
            control->focus_visible = visible;
            sulfur_ui_control_invalidate(control);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    ++context->operation_depth;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (context->focused != NULL) {
        sulfur_ui_control *old = context->focused;
        status = sulfur_ui_control_cancel(old, 0U);
        old->focused = false;
        old->focus_visible = false;
        if (old->ops->focus_changed != NULL) {
            old->ops->focus_changed(old, false);
        }
        sulfur_ui_control_redraw(old);
        sulfur_status queued = sulfur_ui_queue(context, old, SULFUR_UI_FOCUS_LOST,
            SULFUR_UI_SOURCE_KEYBOARD, 0U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = queued;
        }
    }
    context->focused = control;
    if (control != NULL) {
        control->focused = true;
        control->focus_visible = visible;
        if (control->ops->focus_changed != NULL) {
            control->ops->focus_changed(control, true);
        }
        if (visible) {
            sulfur_ui_scroll_control_into_view(control);
        }
        sulfur_ui_control_redraw(control);
        sulfur_status queued = sulfur_ui_queue(context, control, SULFUR_UI_FOCUS_GAINED,
            SULFUR_UI_SOURCE_KEYBOARD, 0U);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = queued;
        }
    }
    sulfur_ui_modal_refresh_variations(context, NULL);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_get_focus(const sulfur_ui_context *context,
                                  sulfur_ui_control **control)
{
    if (context == NULL || control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *control = context->focused != NULL && sulfur_ui_can_focus(context, context->focused)
        ? context->focused : NULL;
    return SULFUR_STATUS_SUCCESS;
}

static bool navigation_before(const sulfur_ui_control *left, const sulfur_ui_control *right)
{
    return left->navigation_order < right->navigation_order ||
        (left->navigation_order == right->navigation_order && left->id < right->id);
}

sulfur_status sulfur_ui_focus_next(sulfur_ui_context *context, bool reverse)
{
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_control *focused = context->focused;
    if (focused != NULL && focused->ops->focus_step != NULL && sulfur_ui_can_focus(context, focused) &&
        focused->ops->focus_step(focused, reverse, false)) {
        return sulfur_ui_focus_control(context, focused, true);
    }
    const sulfur_ui_control *current = context->focused == NULL ? NULL
        : sulfur_ui_selection_tab_anchor(context->focused);
    const sulfur_ui_control *first = NULL;
    const sulfur_ui_control *next = NULL;
    sulfur_ui_control *first_target = NULL;
    sulfur_ui_control *next_target = NULL;
    for (size_t i = 0U; i < context->control_count; ++i) {
        sulfur_ui_control *candidate = context->controls[i];
        if (sulfur_ui_selection_tab_anchor(candidate) != candidate) {
            continue;
        }
        sulfur_ui_control *target = candidate->selection_group != NULL
            ? sulfur_ui_selection_tab_target(candidate)
            : sulfur_ui_can_focus(context, candidate) ? candidate : NULL;
        if (target == NULL) {
            continue;
        }
        if (first == NULL || (reverse ? navigation_before(first, candidate)
                                     : navigation_before(candidate, first))) {
            first = candidate;
            first_target = target;
        }
        if (current != NULL && (reverse ? navigation_before(candidate, current)
                                        : navigation_before(current, candidate)) &&
            (next == NULL || (reverse ? navigation_before(next, candidate)
                                      : navigation_before(candidate, next)))) {
            next = candidate;
            next_target = target;
        }
    }
    sulfur_ui_control *target = next == NULL ? first_target : next_target;
    if (target == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (target->ops->focus_step != NULL) {
        target->ops->focus_step(target, reverse, true);
    }
    return sulfur_ui_focus_control(context, target, true);
}

static sulfur_status set_hover(sulfur_ui_context *context, sulfur_ui_control *hit,
    uint64_t timestamp)
{
    sulfur_ui_control *old = context->hovered;
    if (hit == old) {
        return SULFUR_STATUS_SUCCESS;
    }
    context->hovered = hit;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (old != NULL) {
        sulfur_ui_control_redraw(old);
        if (old->ops->pointer_left != NULL) {
            old->ops->pointer_left(old);
        }
        status = sulfur_ui_queue(context, old, SULFUR_UI_POINTER_LEAVE,
            SULFUR_UI_SOURCE_POINTER, timestamp);
    }
    if (hit != NULL) {
        sulfur_ui_control_redraw(hit);
        if (hit->ops->pointer_entered != NULL) {
            hit->ops->pointer_entered(hit);
        }
        sulfur_status entered = sulfur_ui_queue(context, hit, SULFUR_UI_POINTER_ENTER,
            SULFUR_UI_SOURCE_POINTER, timestamp);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = entered;
        }
    }
    return status;
}

static sulfur_status begin_capture(sulfur_ui_context *context, sulfur_ui_control *control,
    const sulfur_input_event *event, const sulfur_ui_interaction *interaction, bool *handled)
{
    if (control == NULL || !control->accepts_input || control->ops->interact == NULL ||
        context->keyboard_active == control) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (interaction->source == SULFUR_UI_SOURCE_POINTER && sulfur_ui_can_focus(context, control)) {
        sulfur_status status = sulfur_ui_focus_control(context, control, false);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    context->capture = control;
    context->capture_source = interaction->source;
    context->capture_device = event->device_id;
    context->capture_window = event->window_id;
    context->capture_contact_id = event->contact_id;
    sulfur_ui_interaction local = *interaction;
    sulfur_status status = localize_interaction(control, &local);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = control->ops->interact(control, &local, handled);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        (void)sulfur_ui_control_cancel(control, interaction->timestamp);
    } else if (!*handled) {
        context->capture = NULL;
    }
    return status;
}

static sulfur_status pointer_event(sulfur_ui_context *context,
    const sulfur_input_event *event, uint32_t code, bool *handled)
{
    sulfur_ui_control *capture = context->capture;
    bool captured_pointer = capture != NULL &&
        context->capture_source == SULFUR_UI_SOURCE_POINTER;
    if (captured_pointer && (context->capture_device != event->device_id ||
        context->capture_window != event->window_id)) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (event->kind == SULFUR_INPUT_POINTER_LEFT) {
        if (context->pointer_known && (context->pointer_device != event->device_id ||
            context->pointer_window != event->window_id)) {
            return SULFUR_STATUS_SUCCESS;
        }
        context->pointer_known = false;
        sulfur_status status = set_hover(context, NULL, event->monotonic_ns);
        if (captured_pointer) {
            sulfur_status cancelled = sulfur_ui_control_cancel(capture, event->monotonic_ns);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = cancelled;
            }
        }
        return status;
    }
    bool moving = event->kind == SULFUR_INPUT_POINTER_MOVED ||
        event->kind == SULFUR_INPUT_POINTER_ENTERED;
    if (moving) {
        if (!isfinite(event->x) || !isfinite(event->y)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        context->pointer_x = event->x;
        context->pointer_y = event->y;
        context->pointer_device = event->device_id;
        context->pointer_window = event->window_id;
        context->pointer_known = true;
    } else if (code != context->config.bindings.primary_button ||
        !context->pointer_known || context->pointer_device != event->device_id ||
        context->pointer_window != event->window_id) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_interaction interaction = {
        .source = SULFUR_UI_SOURCE_POINTER,
        .x = context->pointer_x - context->config.origin_x,
        .y = context->pointer_y - context->config.origin_y,
        .timestamp = event->monotonic_ns,
    };
    if (moving) {
        sulfur_ui_control *hit = NULL;
        sulfur_status status = find_hit(context, interaction.x, interaction.y, true, &hit);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        status = set_hover(context, hit, event->monotonic_ns);
        if (status == SULFUR_STATUS_SUCCESS && hit != NULL && hit->ops->pointer_moved != NULL) {
            double local_x = interaction.x, local_y = interaction.y;
            status = sulfur_ui_animation_unmap_point(hit, interaction.x, interaction.y, &local_x, &local_y);
            if (status == SULFUR_STATUS_SUCCESS) {
                hit->ops->pointer_moved(hit, local_x, local_y);
            }
        }
        *handled = hit != NULL;
        if (status == SULFUR_STATUS_SUCCESS && captured_pointer && context->capture == capture) {
            interaction.kind = SULFUR_UI_INTERACTION_MOVE;
            status = localize_interaction(capture, &interaction);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = capture->ops->interact(capture, &interaction, handled);
            }
        }
        return status;
    }
    if (captured_pointer && event->kind == SULFUR_INPUT_BUTTON_RELEASED) {
        interaction.kind = SULFUR_UI_INTERACTION_RELEASE;
        sulfur_status status = localize_interaction(capture, &interaction);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = capture->ops->interact(capture, &interaction, handled);
        }
        context->capture = NULL;
        return status;
    }
    if (context->last_touch_ns != 0U && event->device_id == context->last_touch_device &&
        event->window_id == context->last_touch_window &&
        event->monotonic_ns >= context->last_touch_ns &&
        event->monotonic_ns - context->last_touch_ns < 50000000U &&
        interaction.x == context->last_touch_x && interaction.y == context->last_touch_y) {
        *handled = true;
        return SULFUR_STATUS_SUCCESS;
    }
    if (event->kind == SULFUR_INPUT_BUTTON_PRESSED && capture == NULL) {
        sulfur_ui_control *hit = NULL;
        sulfur_status status = find_hit(context, interaction.x, interaction.y, true, &hit);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = begin_capture(context, hit, event, &interaction, handled);
        }
        return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_pane *scroll_pane_at(sulfur_ui_context *context, double x, double y)
{
    for (size_t i = context->control_count; i > 0; --i) {
        sulfur_ui_control *control = context->controls[i - 1U];
        if (!sulfur_ui_control_visible(control) || !sulfur_ui_modal_allows_focus(context, control)) {
            continue;
        }
        sulfur_pane *host = control->decoration_host;
        if (host != NULL && host->layout.overflow == SULFUR_LAYOUT_SCROLL && sulfur_pane_layout_contains(host, x, y)) {
            return host;
        }
        for (sulfur_pane *pane = control->layout_parent; pane != NULL; pane = pane->parent) {
            if (pane->layout.overflow == SULFUR_LAYOUT_SCROLL && sulfur_pane_layout_contains(pane, x, y)) {
                return pane;
            }
        }
    }
    return NULL;
}

static sulfur_status touch_event(sulfur_ui_context *context,
    const sulfur_input_event *event, bool *handled)
{
    sulfur_ui_interaction interaction = {
        .source = SULFUR_UI_SOURCE_TOUCH,
        .x = event->x - context->config.origin_x,
        .y = event->y - context->config.origin_y,
        .timestamp = event->monotonic_ns,
    };
    sulfur_ui_control *touch = context->capture;
    if (touch != NULL && touch->touch_scrolls_on_drag && context->capture_source == SULFUR_UI_SOURCE_TOUCH &&
        context->capture_device == event->device_id && context->capture_window == event->window_id &&
        context->capture_contact_id == event->contact_id && event->kind == SULFUR_INPUT_CONTACT_MOVED) {
        sulfur_pane *pane = scroll_pane_at(context, context->touch_x, context->touch_y);
        sulfur_pane_scroll scroll;
        if (pane != NULL && sulfur_pane_get_scroll(pane, &scroll) == SULFUR_STATUS_SUCCESS &&
            (scroll.max_x > 0.0 || scroll.max_y > 0.0)) {
            double dx = scroll.max_x > 0.0 ? fabs(interaction.x - context->touch_x) : 0.0;
            double dy = scroll.max_y > 0.0 ? fabs(interaction.y - context->touch_y) : 0.0;
            if (fmax(dx, dy) < 6.0) {
                *handled = true;
                return SULFUR_STATUS_SUCCESS;
            }
            context->touch_scrolling = true;
            context->touch_scroll_moved = true;
            context->scroll_device = event->device_id;
            context->scroll_window = event->window_id;
            context->scroll_contact = event->contact_id;
            sulfur_status status = sulfur_ui_control_cancel(touch, event->monotonic_ns);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
    }
    if (context->touch_scrolling && context->scroll_device == event->device_id &&
        context->scroll_window == event->window_id && context->scroll_contact == event->contact_id) {
        if (event->kind == SULFUR_INPUT_CONTACT_MOVED) {
            sulfur_pane *pane = scroll_pane_at(context, context->touch_x, context->touch_y);
            if (pane != NULL) {
                double dx = context->touch_x - interaction.x, dy = context->touch_y - interaction.y;
                *handled = fabs(sulfur_pane_scroll_by(pane, false, dx) - dx) > 1e-8;
                *handled |= fabs(sulfur_pane_scroll_by(pane, true, dy) - dy) > 1e-8;
                if (*handled) {
                    context->touch_scroll_moved = true;
                    sulfur_ui_mark_dirty(context);
                }
            }
            context->touch_x = interaction.x;
            context->touch_y = interaction.y;
            *handled |= context->touch_scroll_moved;
        } else {
            context->touch_scrolling = false;
            *handled = context->touch_scroll_moved;
            if (*handled && event->kind == SULFUR_INPUT_CONTACT_ENDED) {
                context->last_touch_ns = event->monotonic_ns;
                context->last_touch_device = event->device_id;
                context->last_touch_window = event->window_id;
                context->last_touch_x = interaction.x;
                context->last_touch_y = interaction.y;
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (event->kind == SULFUR_INPUT_CONTACT_BEGAN) {
        if (!isfinite(interaction.x) || !isfinite(interaction.y)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (context->capture != NULL) {
            return SULFUR_STATUS_SUCCESS;
        }
        sulfur_ui_control *hit = NULL;
        sulfur_status status = find_hit(context, interaction.x, interaction.y, true, &hit);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = begin_capture(context, hit, event, &interaction, handled);
        }
        if (status == SULFUR_STATUS_SUCCESS && context->capture != NULL &&
            context->capture->touch_scrolls_on_drag) {
            context->touch_x = interaction.x;
            context->touch_y = interaction.y;
        }
        if (status == SULFUR_STATUS_SUCCESS && !*handled && !context->touch_scrolling &&
            scroll_pane_at(context, interaction.x, interaction.y) != NULL) {
            context->touch_scrolling = true;
            context->touch_scroll_moved = false;
            context->scroll_device = event->device_id;
            context->scroll_window = event->window_id;
            context->scroll_contact = event->contact_id;
            context->touch_x = interaction.x;
            context->touch_y = interaction.y;
        }
        return status;
    }
    sulfur_ui_control *control = context->capture;
    if (control == NULL || context->capture_source != SULFUR_UI_SOURCE_TOUCH ||
        context->capture_device != event->device_id || context->capture_window != event->window_id ||
        context->capture_contact_id != event->contact_id) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (event->kind == SULFUR_INPUT_CONTACT_MOVED) {
        interaction.kind = SULFUR_UI_INTERACTION_MOVE;
    } else {
        interaction.kind = event->kind == SULFUR_INPUT_CONTACT_ENDED
            ? SULFUR_UI_INTERACTION_RELEASE : SULFUR_UI_INTERACTION_CONTACT_CANCEL;
        context->last_touch_ns = event->monotonic_ns;
        context->last_touch_device = event->device_id;
        context->last_touch_window = event->window_id;
        context->last_touch_x = interaction.x;
        context->last_touch_y = interaction.y;
    }
    sulfur_status status = localize_interaction(control, &interaction);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = control->ops->interact(control, &interaction, handled);
    }
    if (interaction.kind != SULFUR_UI_INTERACTION_MOVE) {
        context->capture = NULL;
    }
    return status;
}

static sulfur_status route_input(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    if (control == NULL || !control->enabled || !control->visible || !control->accepts_input ||
        control->ops->input == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    return control->ops->input(control, event, source, code, handled);
}

static sulfur_status focus_input(sulfur_ui_context *context, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    sulfur_ui_input_bindings *bindings = &context->config.bindings;
    sulfur_ui_control *control = context->focused;
    if (control != NULL && !sulfur_ui_can_focus(context, control)) {
        control = NULL;
    }
    sulfur_status status = control == NULL ? SULFUR_STATUS_SUCCESS
        : sulfur_ui_selection_input(control, event, source, code, handled);
    if (status == SULFUR_STATUS_SUCCESS && !*handled) {
        status = route_input(control, event, source, code, handled);
    }
    if (status != SULFUR_STATUS_SUCCESS || *handled) {
        return status;
    }
    if (source == SULFUR_UI_SOURCE_CONTROLLER) {
        if (event->kind == SULFUR_INPUT_BUTTON_PRESSED && code != 0U &&
            (code == bindings->controller_next || code == bindings->controller_previous)) {
            status = sulfur_ui_focus_next(context, code == bindings->controller_previous);
            *handled = context->focused != NULL && sulfur_ui_can_focus(context, context->focused);
        }
        return status;
    }
    bool pressed = event->kind == SULFUR_INPUT_KEY_PRESSED;
    if (code == bindings->shift_left || code == bindings->shift_right) {
        if (pressed || event->kind == SULFUR_INPUT_KEY_RELEASED) {
            context->shift_down = pressed;
        }
    } else if (pressed && code == bindings->tab) {
        status = sulfur_ui_focus_next(context, context->shift_down ||
            (event->modifiers & SULFUR_INPUT_MOD_SHIFT) != 0U);
        *handled = context->focused != NULL && sulfur_ui_can_focus(context, context->focused);
    } else if (pressed && code == bindings->escape) {
        sulfur_ui_control *active = context->capture != NULL ? context->capture : context->keyboard_active;
        if (active != NULL) {
            *handled = true;
            status = sulfur_ui_control_cancel(active, event->monotonic_ns);
        }
    } else if (pressed && code == bindings->enter) {
        for (size_t i = 0U; i < context->control_count; ++i) {
            sulfur_ui_control *candidate = context->controls[i];
            if (candidate->ops->is_default != NULL && candidate->ops->is_default(candidate) &&
                candidate->enabled && candidate->visible && candidate->accepts_input &&
                sulfur_ui_modal_allows_focus(context, candidate)) {
                *handled = true;
                return candidate->ops->activate(candidate, source, event->monotonic_ns);
            }
        }
    } else if (control != NULL && (pressed || event->kind == SULFUR_INPUT_KEY_REPEATED) &&
        (code == bindings->up || code == bindings->down ||
         code == bindings->page_up || code == bindings->page_down)) {
        double delta = code == bindings->page_up || code == bindings->page_down ? 160.0 : 24.0;
        if (code == bindings->up || code == bindings->page_up) {
            delta = -delta;
        }
        if (fabs(sulfur_pane_scroll_by(control->layout_parent, true, delta) - delta) > 1e-8) {
            sulfur_ui_mark_dirty(context);
            *handled = true;
        }
    } else if (event->kind == SULFUR_INPUT_KEY_REPEATED && code == bindings->tab) {
        *handled = control != NULL;
    }
    return status;
}

sulfur_status sulfur_ui_handle_input(sulfur_ui_context *context,
    const sulfur_input_event *event, bool *handled)
{
    if (context == NULL || event == NULL || handled == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *handled = false;
    if (context->config.window_id != 0U && event->window_id != context->config.window_id &&
        event->kind != SULFUR_INPUT_EVENTS_LOST && event->kind != SULFUR_INPUT_DEVICE_DISCONNECTED) {
        return SULFUR_STATUS_SUCCESS;
    }

    /* Positions arrive in window coordinates; controls work in the logical space of the region. */
    sulfur_input_event logical;
    if (context->scaling_enabled) {
        logical = *event;
        (void)sulfur_ui_to_logical(context, isfinite(event->x) ? event->x : 0.0,
            isfinite(event->y) ? event->y : 0.0, &logical.x, &logical.y);
        logical.x += context->config.origin_x;
        logical.y += context->config.origin_y;
        event = &logical;
    }
    sulfur_input_event_kind kind = event->kind;
    bool button = kind == SULFUR_INPUT_BUTTON_PRESSED || kind == SULFUR_INPUT_BUTTON_RELEASED;
    bool key = kind == SULFUR_INPUT_KEY_PRESSED || kind == SULFUR_INPUT_KEY_RELEASED ||
        kind == SULFUR_INPUT_KEY_REPEATED;
    bool controller = false;
    uint32_t code = (uint32_t)event->control_index;
    if (context->config.input != NULL && (button || key)) {
        sulfur_input_control input_control = {0};
        sulfur_status status = sulfur_input_control_get(context->config.input,
            event->device_id, event->control_index, &input_control);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        code = input_control.meaning != 0U ? input_control.meaning : input_control.native_code;
        if (button) {
            sulfur_input_device_information info = {0};
            status = sulfur_input_device_get(context->config.input, event->device_id, &info);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            controller = info.classification == SULFUR_INPUT_CLASS_CONTROLLER;
        }
    }

    ++context->operation_depth;
    sulfur_status status = resolve_control_layout(context);
    if (status == SULFUR_STATUS_SUCCESS && context->capture != NULL &&
        !sulfur_ui_control_visible(context->capture)) {
        status = sulfur_ui_control_cancel(context->capture, event->monotonic_ns);
    }
    if (status == SULFUR_STATUS_SUCCESS && context->focused != NULL &&
        !sulfur_pane_layout_visible(context->focused->layout_parent)) {
        status = sulfur_ui_focus_control(context, NULL, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_context_handle_input(context, event, code, controller, handled);
    }
    if (status == SULFUR_STATUS_SUCCESS && !*handled) {
        if (kind == SULFUR_INPUT_MODIFIERS_CHANGED) {
            context->shift_down = (event->modifiers & SULFUR_INPUT_MOD_SHIFT) != 0U;
        } else if ((kind == SULFUR_INPUT_FOCUS_CHANGED && !event->focused) ||
                   kind == SULFUR_INPUT_EVENTS_LOST || kind == SULFUR_INPUT_DEVICE_DISCONNECTED) {
            if (kind == SULFUR_INPUT_FOCUS_CHANGED || event->device_id == 0U ||
                context->scroll_device == event->device_id) {
                context->touch_scrolling = false;
            }
            bool all = kind == SULFUR_INPUT_FOCUS_CHANGED || event->device_id == 0U;
            if (context->capture != NULL && (all || context->capture_device == event->device_id)) {
                status = sulfur_ui_control_cancel(context->capture, event->monotonic_ns);
            }
            if (context->keyboard_active != NULL &&
                (all || context->keyboard_device == event->device_id)) {
                sulfur_status cancelled = sulfur_ui_control_cancel(context->keyboard_active,
                    event->monotonic_ns);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = cancelled;
                }
            }
            if (context->pointer_known && (all || context->pointer_device == event->device_id)) {
                context->pointer_known = false;
                sulfur_status left = set_hover(context, NULL, event->monotonic_ns);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = left;
                }
            }
            if (kind == SULFUR_INPUT_FOCUS_CHANGED) {
                sulfur_status unfocused = sulfur_ui_focus_control(context, NULL, false);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = unfocused;
                }
                context->shift_down = false;
            }
        } else if (kind == SULFUR_INPUT_SCROLLED && context->pointer_known &&
                   context->pointer_device == event->device_id && context->pointer_window == event->window_id) {
            sulfur_input_event scroll = *event;
            scroll.value = -event->value;
            sulfur_ui_control *hit = NULL;
            status = find_hit(context, context->pointer_x - context->config.origin_x,
                context->pointer_y - context->config.origin_y, true, &hit);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = route_input(hit, &scroll, SULFUR_UI_SOURCE_POINTER, code, handled);
            }
            if (status == SULFUR_STATUS_SUCCESS && !*handled && context->capture == NULL &&
                event->control_index <= 1U && isfinite(event->value)) {
                sulfur_pane *pane = scroll_pane_at(context, context->pointer_x - context->config.origin_x,
                    context->pointer_y - context->config.origin_y);
                double delta = scroll.value * 28.0;
                if (pane != NULL && fabs(sulfur_pane_scroll_by(pane, event->control_index == 0U, delta) - delta) > 1e-8) {
                    sulfur_ui_mark_dirty(context);
                    *handled = true;
                }
            }

        } else if (controller || key) {
            status = focus_input(context, event,
                controller ? SULFUR_UI_SOURCE_CONTROLLER : SULFUR_UI_SOURCE_KEYBOARD, code, handled);
        } else if (button || kind == SULFUR_INPUT_POINTER_MOVED ||
                   kind == SULFUR_INPUT_POINTER_ENTERED || kind == SULFUR_INPUT_POINTER_LEFT) {
            status = pointer_event(context, event, code, handled);
        } else if (kind >= SULFUR_INPUT_CONTACT_BEGAN && kind <= SULFUR_INPUT_CONTACT_CANCELLED) {
            status = touch_event(context, event, handled);
        } else if (kind == SULFUR_INPUT_TEXT_PREEDIT || kind == SULFUR_INPUT_TEXT_COMMITTED) {
            sulfur_ui_control *control = context->focused;
            if (control != NULL && sulfur_ui_can_focus(context, control)) {
                status = route_input(control, event, SULFUR_UI_SOURCE_KEYBOARD, 0U, handled);
            }
        }
    }
    sulfur_ui_modal_refresh_variations(context, event);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_render(sulfur_ui_context *context,
                                sulfur_graphics_target *target, float scale)
{
    return sulfur_ui_render_link(context, target, scale, NULL);
}

sulfur_status sulfur_ui_render_link(sulfur_ui_context *context, sulfur_graphics_target *target,
    float scale, const sulfur_ui_pane_link *link)
{
    if (context == NULL || target == NULL || context->config.graphics == NULL ||
        !isfinite(scale) || scale <= 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status layout = resolve_control_layout(context);
    if (layout != SULFUR_STATUS_SUCCESS) {
        return layout;
    }
    if (context->focused != NULL && !sulfur_pane_layout_visible(context->focused->layout_parent)) {
        ++context->operation_depth;
        sulfur_status status = sulfur_ui_focus_control(context, NULL, false);
        --context->operation_depth;
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_ui_notify_dirty(context);
            return status;
        }
    }
    sulfur_mat4f previous = {0};
    sulfur_status status = sulfur_graphics_get_mapping(target, &previous);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    float clip[4];
    status = sulfur_graphics_get_clip(target, &clip[0], &clip[1], &clip[2], &clip[3]);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    ++context->operation_depth;
    sulfur_ui_modal_refresh_variations(context, NULL);
    context->drawn_revision = context->revision;
    sulfur_ui_mark_clean(context);
    /* Logical coordinates map into the region by the presentation scale and offset. The display scale
       stays separate: it only sets the resolution at which text, SVG and images rasterize. */
    const double raster = (double)scale * fmax(context->logical_scale_x, context->logical_scale_y);
    context->render_scale = raster;
    status = sulfur_graphics_set_mapping(target, sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){
            (float)(context->logical_offset_x + (link == NULL ? 0.0 : link->offset_x)),
            (float)(context->logical_offset_y + (link == NULL ? 0.0 : link->offset_y)), 0.0f}),
        sulfur_transform_scale_f32((sulfur_vec3f){(float)context->logical_scale_x,
            (float)context->logical_scale_y, 1.0f})));
    if (status == SULFUR_STATUS_SUCCESS && context->scaling_enabled) {
        float x, y, width, height;
        status = sulfur_graphics_get_clip_mapped(target, &x, &y, &width, &height);
        if (status == SULFUR_STATUS_SUCCESS) {
            const float left = fmaxf(x, 0.0f), top = fmaxf(y, 0.0f);
            const float right = fminf(x + width, (float)context->config.width);
            const float bottom = fminf(y + height, (float)context->config.height);
            status = sulfur_graphics_set_clip_mapped(target, left, top, fmaxf(0.0f, right - left),
                fmaxf(0.0f, bottom - top));
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && link != NULL) {
        status = sulfur_ui_pane_link_draw(link, target, scale);
    }
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS &&
         i < context->control_count; ++i) {
        sulfur_ui_control *control = context->controls[i];
        if (sulfur_ui_control_modal(control) == NULL) {
            status = sulfur_ui_render_control(control, target, raster);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_context_render(context, target, raster);
    }
    sulfur_status restore = sulfur_graphics_set_mapping(target, previous);
    if (status == SULFUR_STATUS_SUCCESS) status = restore;
    restore = sulfur_graphics_set_clip(target, clip[0], clip[1], clip[2], clip[3]);
    if (status == SULFUR_STATUS_SUCCESS) status = restore;
    if (status != SULFUR_STATUS_SUCCESS) {
        context->dirty = true;
        ++context->revision;
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}
