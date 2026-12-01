#define _POSIX_C_SOURCE 200809L

#include "ui/ui_internal.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

const sulfur_event_type sulfur_ui_modal_event_type = {
    .size = sizeof(sulfur_ui_modal_event),
};

static sulfur_status modal_queue(sulfur_ui_modal *modal,
    sulfur_ui_modal_event_kind kind, sulfur_ui_modal_close_reason reason,
    uint64_t timestamp)
{
    sulfur_ui_modal_event event = {
        .context_id = modal->context->config.context_id,
        .modal_id = modal->id,
        .kind = kind,
        .reason = reason,
        .monotonic_ns = timestamp,
    };
    return sulfur_event_enqueue(modal->context->config.events,
                                &sulfur_ui_modal_event_type, &event);
}

static void modal_close_children(sulfur_ui_modal *modal,
                                 sulfur_ui_modal_close_reason reason,
                                 uint64_t timestamp)
{
    for (size_t i = modal->context->modal_count; i > 0U; --i) {
        sulfur_ui_modal *child = modal->context->modals[i - 1U];
        if (child->parent == modal && child->open) {
            child->open = false;
            (void)modal_queue(child, SULFUR_UI_MODAL_CLOSED,
                              reason == SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC
                                  ? SULFUR_UI_MODAL_CLOSED_PARENT : reason,
                              timestamp);
            modal_close_children(child, SULFUR_UI_MODAL_CLOSED_PARENT, timestamp);
        }
    }
}

static sulfur_status modal_reposition(sulfur_ui_modal *modal)
{
    double left = 0.0;
    double top = 0.0;
    double right = left + modal->context->config.width;
    double bottom = top + modal->context->config.height;
    double width = modal->bounds.width;
    double height = modal->bounds.height;

    double border = modal->appearance.border_thickness;
    sulfur_ui_insets padding = modal->appearance.padding;
    if (modal->content_size && modal->layout_pane != NULL) {
        sulfur_status status = sulfur_pane_measure(modal->layout_pane, &width, &height);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        width += 2 * border + padding.left + padding.right;
        height += 2 * border + padding.top + padding.bottom;
    }

    if (modal->boundary.restrict_dimensions) {
        double available_width = fmax(0.0, right - left);
        double available_height = fmax(0.0, bottom - top);
        if (modal->max_width > 0.0) available_width = fmin(available_width, modal->max_width);
        if (modal->max_height > 0.0) available_height = fmin(available_height, modal->max_height);
        width = fmin(width, available_width);
        height = fmin(height, available_height);
    }
    if (width < modal->min_width) width = modal->min_width;
    if (height < modal->min_height) height = modal->min_height;
    if (modal->max_width > 0.0) width = fmin(width, modal->max_width);
    if (modal->max_height > 0.0) height = fmin(height, modal->max_height);

    double x = modal->bounds.x;
    double y = modal->bounds.y;
    if (modal->position == SULFUR_UI_MODAL_CENTERED) {
        x = left + (modal->context->config.width - width) * 0.5;
        y = top + (modal->context->config.height - height) * 0.5;
    } else if (modal->position == SULFUR_UI_MODAL_POINTER) {
        double px = modal->context->pointer_known ? modal->context->pointer_x : left;
        double py = modal->context->pointer_known ? modal->context->pointer_y : top;
        x = px + modal->offset_x;
        y = py + modal->offset_y;
    } else if (modal->position == SULFUR_UI_MODAL_ANCHORED) {
        sulfur_ui_rect a = modal->anchor != NULL
            ? modal->anchor->bounds : modal->anchor_rect;
        if (modal->anchor != NULL) {
            sulfur_ui_modal *anchor_modal = modal->anchor->modal;
            if (anchor_modal != NULL) {
                a.x += anchor_modal->bounds.x;
                a.y += anchor_modal->bounds.y;
            } else {
                a.x += modal->context->config.origin_x;
                a.y += modal->context->config.origin_y;
            }
        }
        sulfur_ui_modal_side side = modal->side;
        double desired_x = a.x;
        double desired_y = a.y;
        if (side == SULFUR_UI_MODAL_ABOVE) desired_y = a.y - height - modal->spacing;
        if (side == SULFUR_UI_MODAL_BELOW) desired_y = a.y + a.height + modal->spacing;
        if (side == SULFUR_UI_MODAL_LEFT) desired_x = a.x - width - modal->spacing;
        if (side == SULFUR_UI_MODAL_RIGHT) desired_x = a.x + a.width + modal->spacing;

        if (side == SULFUR_UI_MODAL_ABOVE || side == SULFUR_UI_MODAL_BELOW) {
            if (modal->alignment == SULFUR_UI_MODAL_ALIGN_START) desired_x = a.x;
            if (modal->alignment == SULFUR_UI_MODAL_ALIGN_CENTER) desired_x = a.x + (a.width - width) * 0.5;
            if (modal->alignment == SULFUR_UI_MODAL_ALIGN_END) desired_x = a.x + a.width - width;
        } else {
            if (modal->alignment == SULFUR_UI_MODAL_ALIGN_START) desired_y = a.y;
            if (modal->alignment == SULFUR_UI_MODAL_ALIGN_CENTER) desired_y = a.y + (a.height - height) * 0.5;
            if (modal->alignment == SULFUR_UI_MODAL_ALIGN_END) desired_y = a.y + a.height - height;
        }
        desired_x += modal->offset_x;
        desired_y += modal->offset_y;

        if (modal->boundary.flip) {
            if (side == SULFUR_UI_MODAL_BELOW && desired_y + height > bottom) {
                side = SULFUR_UI_MODAL_ABOVE;
                desired_y = a.y - height - modal->spacing;
            } else if (side == SULFUR_UI_MODAL_ABOVE && desired_y < top) {
                side = SULFUR_UI_MODAL_BELOW;
                desired_y = a.y + a.height + modal->spacing;
            } else if (side == SULFUR_UI_MODAL_RIGHT && desired_x + width > right) {
                side = SULFUR_UI_MODAL_LEFT;
                desired_x = a.x - width - modal->spacing;
            } else if (side == SULFUR_UI_MODAL_LEFT && desired_x < left) {
                side = SULFUR_UI_MODAL_RIGHT;
                desired_x = a.x + a.width + modal->spacing;
            }
        }
        x = desired_x;
        y = desired_y;
    }

    if (modal->boundary.shift) {
        x = fmin(fmax(x, left), fmax(left, right - width));
        y = fmin(fmax(y, top), fmax(top, bottom - height));
    }

    if (width != modal->bounds.width || height != modal->bounds.height) {
        modal->bounds.width = width;
        modal->bounds.height = height;
        (void)modal_queue(modal, SULFUR_UI_MODAL_SIZE_CHANGED,
                          SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC, 0U);
    }
    if (x != modal->bounds.x || y != modal->bounds.y) {
        modal->bounds.x = x;
        modal->bounds.y = y;
        (void)modal_queue(modal, SULFUR_UI_MODAL_POSITION_CHANGED,
                          SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC, 0U);
    }
    if (modal->layout_pane != NULL) {
        sulfur_status status = sulfur_pane_arrange(modal->layout_pane,
            (sulfur_layout_rect){x + border + padding.left, y + border + padding.top,
                fmax(0.0, width - 2 * border - padding.left - padding.right),
                fmax(0.0, height - 2 * border - padding.top - padding.bottom)});
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_ui_mark_dirty(modal->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_create(sulfur_ui_context *context,
                                     sulfur_ui_modal **modal)
{
    if (context == NULL || modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *modal = NULL;
    if (context->next_modal_id == UINT64_MAX) return SULFUR_STATUS_INVALID_RANGE;
    if (context->modal_count == context->modal_capacity) {
        size_t capacity = context->modal_capacity == 0U ? 8U : context->modal_capacity * 2U;
        if (capacity < context->modal_capacity || capacity > SIZE_MAX / sizeof(*context->modals))
            return SULFUR_STATUS_INVALID_RANGE;
        sulfur_ui_modal **grown = realloc(context->modals, capacity * sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        context->modals = grown;
        context->modal_capacity = capacity;
    }
    sulfur_ui_modal *created = calloc(1U, sizeof(*created));
    if (created == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    created->context = context;
    created->id = context->next_modal_id++;
    if (created->id == 0U) created->id = context->next_modal_id++;
    created->position = SULFUR_UI_MODAL_EXPLICIT;
    created->bounds = (sulfur_ui_rect){context->config.origin_x,
                                       context->config.origin_y,
                                       240.0, 160.0};
    created->dismissal.outside_press = true;
    created->dismissal.escape = true;
    created->dismissal.controller_cancel = true;
    created->dismissal.consume_outside_press = true;
    created->boundary.flip = true;
    created->boundary.shift = true;
    created->boundary.restrict_dimensions = true;
    created->appearance.background = (sulfur_graphics_color){0.98f, 0.98f, 0.98f, 1.0f};
    created->appearance.border = (sulfur_graphics_color){0.50f, 0.50f, 0.50f, 1.0f};
    created->appearance.border_thickness = 1.0;
    created->appearance.corner_radius = 8.0;
    created->appearance.dim_color = (sulfur_graphics_color){0.0f, 0.0f, 0.0f, 0.45f};
    context->modals[context->modal_count++] = created;
    *modal = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_modal_destroy(sulfur_ui_modal *modal)
{
    if (modal == NULL) return;
    sulfur_ui_context *context = modal->context;
    ++context->operation_depth;
    if (modal->open) (void)sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_OWNER);
    for (size_t i = 0U; i < modal->control_count; ++i) {
        modal->controls[i]->modal = NULL;
    }
    for (size_t i = 0U; i < context->modal_count; ++i) {
        if (context->modals[i]->parent == modal) {
            context->modals[i]->parent = NULL;
        }
    }
    if (modal->layout_pane != NULL) {
        for (size_t i = 0U; i < context->control_count; ++i) {
            sulfur_ui_control *control = context->controls[i];
            if (sulfur_ui_control_modal(control) == modal) {
                sulfur_pane_detach_control(control->layout_parent, control);
            }
        }
        sulfur_pane_destroy(modal->layout_pane);
    }
    sulfur_ui_skin_release(&modal->skin);
    free(modal->controls);
    for (size_t i = context->modal_count; i > 0U; --i) {
        if (context->modals[i - 1U] == modal) {
            memmove(&context->modals[i - 1U], &context->modals[i],
                    (context->modal_count - i) * sizeof(*context->modals));
            --context->modal_count;
            break;
        }
    }
    sulfur_ui_mark_dirty(context);
    free(modal);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
}

sulfur_status sulfur_ui_modal_get_pane(sulfur_ui_modal *modal, sulfur_pane **pane)
{
    if (modal == NULL || pane == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (modal->layout_pane == NULL) {
        sulfur_status status = sulfur_pane_create_detached(&modal->layout_pane);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        status = modal_reposition(modal);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    *pane = modal->layout_pane;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_ui_modal *sulfur_ui_control_modal(const sulfur_ui_control *control)
{
    if (control->modal != NULL || control->layout_parent == NULL) {
        return control->modal;
    }
    const sulfur_pane *root = control->layout_parent;
    while (root->parent != NULL) {
        root = root->parent;
    }
    sulfur_ui_context *context = control->context;
    for (size_t i = 0; i < context->modal_count; ++i) {
        if (context->modals[i]->layout_pane == root) {
            return context->modals[i];
        }
    }
    return NULL;
}

uint64_t sulfur_ui_modal_id(const sulfur_ui_modal *modal)
{
    return modal == NULL ? 0U : modal->id;
}

bool sulfur_ui_modal_is_open(const sulfur_ui_modal *modal)
{
    return modal != NULL && modal->open;
}

sulfur_status sulfur_ui_modal_open(sulfur_ui_modal *modal)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (modal->open) return SULFUR_STATUS_SUCCESS;
    sulfur_ui_context *context = modal->context;
    ++context->operation_depth;
    modal->previous_focus = context->focused;
    modal->open = true;
    (void)modal_reposition(modal);
    if (modal->blocking && !modal->passive) {
        if (context->capture != NULL && !sulfur_ui_modal_allows_focus(context, context->capture)) {
            (void)sulfur_ui_control_cancel(context->capture, 0U);
        }
        if (modal->initial_focus == NULL ||
            sulfur_ui_focus_control(context, modal->initial_focus, true) != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_ui_focus_control(context, NULL, false);
            (void)sulfur_ui_focus_next(context, false);
        }
    }
    sulfur_status status = modal_queue(modal, SULFUR_UI_MODAL_OPENED,
        SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC, 0U);
    sulfur_ui_mark_dirty(context);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_modal_close(sulfur_ui_modal *modal,
                                    sulfur_ui_modal_close_reason reason)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (!modal->open) return SULFUR_STATUS_SUCCESS;
    sulfur_ui_context *context = modal->context;
    ++context->operation_depth;
    modal_close_children(modal, reason, 0U);
    modal->open = false;
    if (context->capture != NULL && !sulfur_ui_modal_allows_focus(context, context->capture)) {
        (void)sulfur_ui_control_cancel(context->capture, 0U);
    }
    if (modal->previous_focus != NULL &&
        sulfur_ui_focus_control(context, modal->previous_focus, true) != SULFUR_STATUS_SUCCESS) {
        modal->previous_focus = NULL;
    }
    if (context->focused != NULL && !sulfur_ui_modal_allows_focus(context, context->focused)) {
        (void)sulfur_ui_focus_control(context, NULL, false);
    }
    sulfur_status status = modal_queue(modal, SULFUR_UI_MODAL_CLOSED, reason, 0U);
    sulfur_ui_mark_dirty(context);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_modal_toggle(sulfur_ui_modal *modal)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    return modal->open ? sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC)
                       : sulfur_ui_modal_open(modal);
}

sulfur_status sulfur_ui_modal_set_parent(sulfur_ui_modal *modal,
                                         sulfur_ui_modal *parent)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (parent != NULL && parent->context != modal->context) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (const sulfur_ui_modal *ancestor = parent; ancestor != NULL; ancestor = ancestor->parent) {
        if (ancestor == modal) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    modal->parent = parent;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_set_owner(sulfur_ui_modal *modal,
                                        sulfur_ui_control *owner)
{
    if (modal == NULL || (owner != NULL && owner->context != modal->context))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->owner = owner;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_set_bounds(sulfur_ui_modal *modal,
                                         sulfur_ui_rect bounds)
{
    if (modal == NULL || !isfinite(bounds.x) || !isfinite(bounds.y) ||
        !isfinite(bounds.width) || !isfinite(bounds.height) ||
        bounds.width < 0.0 || bounds.height < 0.0)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    if (bounds.width != 0.0) modal->position = SULFUR_UI_MODAL_EXPLICIT;
    modal->bounds = bounds;
    return modal_reposition(modal);
}

sulfur_status sulfur_ui_modal_get_bounds(const sulfur_ui_modal *modal,
                                         sulfur_ui_rect *bounds)
{
    if (modal == NULL || bounds == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *bounds = modal->bounds;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_set_explicit_position(sulfur_ui_modal *modal,
                                                     double x, double y)
{
    if (modal == NULL || !isfinite(x) || !isfinite(y)) return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->position = SULFUR_UI_MODAL_EXPLICIT;
    modal->bounds.x = x;
    modal->bounds.y = y;
    return modal_reposition(modal);
}

sulfur_status sulfur_ui_modal_set_pointer_position(sulfur_ui_modal *modal,
                                                    double offset_x,
                                                    double offset_y)
{
    if (modal == NULL || !isfinite(offset_x) || !isfinite(offset_y))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->position = SULFUR_UI_MODAL_POINTER;
    modal->offset_x = offset_x;
    modal->offset_y = offset_y;
    return modal_reposition(modal);
}

sulfur_status sulfur_ui_modal_set_centered(sulfur_ui_modal *modal)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->position = SULFUR_UI_MODAL_CENTERED;
    return modal_reposition(modal);
}

sulfur_status sulfur_ui_modal_set_anchor(sulfur_ui_modal *modal,
    sulfur_ui_control *anchor, sulfur_ui_modal_side side,
    sulfur_ui_modal_alignment alignment, double spacing,
    double offset_x, double offset_y)
{
    if (modal == NULL || anchor == NULL || anchor->context != modal->context ||
        !isfinite(spacing) || !isfinite(offset_x) || !isfinite(offset_y))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->position = SULFUR_UI_MODAL_ANCHORED;
    modal->anchor = anchor;
    modal->side = side;
    modal->alignment = alignment;
    modal->spacing = spacing;
    modal->offset_x = offset_x;
    modal->offset_y = offset_y;
    return modal_reposition(modal);
}

sulfur_status sulfur_ui_modal_set_anchor_rect(sulfur_ui_modal *modal,
    sulfur_ui_rect anchor, sulfur_ui_modal_side side,
    sulfur_ui_modal_alignment alignment, double spacing,
    double offset_x, double offset_y)
{
    if (modal == NULL || !isfinite(anchor.x) || !isfinite(anchor.y) ||
        !isfinite(anchor.width) || !isfinite(anchor.height) ||
        !isfinite(spacing) || !isfinite(offset_x) || !isfinite(offset_y))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->position = SULFUR_UI_MODAL_ANCHORED;
    modal->anchor = NULL;
    modal->anchor_rect = anchor;
    modal->side = side;
    modal->alignment = alignment;
    modal->spacing = spacing;
    modal->offset_x = offset_x;
    modal->offset_y = offset_y;
    return modal_reposition(modal);
}

sulfur_status sulfur_ui_modal_set_size_limits(sulfur_ui_modal *modal,
    double min_width, double min_height, double max_width, double max_height)
{
    if (modal == NULL || min_width < 0.0 || min_height < 0.0 ||
        max_width < 0.0 || max_height < 0.0 ||
        (max_width > 0.0 && max_width < min_width) ||
        (max_height > 0.0 && max_height < min_height))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->min_width = min_width;
    modal->min_height = min_height;
    modal->max_width = max_width;
    modal->max_height = max_height;
    return modal_reposition(modal);
}

sulfur_status sulfur_ui_modal_set_fixed_size(sulfur_ui_modal *modal,
                                             double width, double height)
{
    if (modal == NULL || !isfinite(width) || !isfinite(height) || width < 0.0 || height < 0.0)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->bounds.width = width;
    modal->bounds.height = height;
    modal->content_size = false;
    return modal_reposition(modal);
}

sulfur_status sulfur_ui_modal_set_content_size(sulfur_ui_modal *modal,
                                               bool enabled)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->content_size = enabled;
    if (enabled) {
        double width = modal->appearance.padding.left + modal->appearance.padding.right;
        double height = modal->appearance.padding.top + modal->appearance.padding.bottom;
        for (size_t i = 0U; i < modal->control_count; ++i) {
            sulfur_ui_rect bounds = {0};
            if (sulfur_ui_control_get_bounds(modal->controls[i], &bounds) == SULFUR_STATUS_SUCCESS) {
                width = fmax(width, bounds.x - modal->bounds.x + bounds.width);
                height = fmax(height, bounds.y - modal->bounds.y + bounds.height);
            }
        }
        modal->bounds.width = fmax(modal->min_width, width);
        modal->bounds.height = fmax(modal->min_height, height);
    }
    return modal_reposition(modal);
}

sulfur_status sulfur_ui_modal_set_blocking(sulfur_ui_modal *modal, bool blocking)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->blocking = blocking;
    sulfur_ui_mark_dirty(modal->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_set_passive(sulfur_ui_modal *modal, bool passive)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->passive = passive;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_set_initial_focus(sulfur_ui_modal *modal,
                                                sulfur_ui_control *control)
{
    if (modal == NULL || (control != NULL &&
        (control->context != modal->context || sulfur_ui_control_modal(control) != modal)))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->initial_focus = control;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_set_dismissal(sulfur_ui_modal *modal,
    sulfur_ui_modal_dismissal dismissal)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->dismissal = dismissal;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_set_boundary_behavior(sulfur_ui_modal *modal,
    sulfur_ui_modal_boundary_behavior behavior)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->boundary = behavior;
    return modal_reposition(modal);
}

sulfur_status sulfur_ui_modal_set_appearance(sulfur_ui_modal *modal,
    const sulfur_ui_modal_appearance *appearance)
{
    if (modal == NULL || appearance == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->appearance = *appearance;
    sulfur_ui_mark_dirty(modal->context);
    sulfur_ui_notify_dirty(modal->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_add_control(sulfur_ui_modal *modal,
                                          sulfur_ui_control *control)
{
    if (modal == NULL || control == NULL || control->context != modal->context)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0U; i < modal->control_count; ++i) {
        if (modal->controls[i] == control) return SULFUR_STATUS_SUCCESS;
    }
    if (modal->control_count == modal->control_capacity) {
        size_t capacity = modal->control_capacity == 0U ? 8U : modal->control_capacity * 2U;
        sulfur_ui_control **grown = realloc(modal->controls, capacity * sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        modal->controls = grown;
        modal->control_capacity = capacity;
    }
    ++modal->context->operation_depth;
    if (control->modal != NULL) {
        (void)sulfur_ui_modal_remove_control(control->modal, control);
    }
    sulfur_pane_detach_control(control->layout_parent, control);
    control->modal = modal;
    modal->controls[modal->control_count++] = control;
    --modal->context->operation_depth;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_remove_control(sulfur_ui_modal *modal,
                                             sulfur_ui_control *control)
{
    if (modal == NULL || control == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0U; i < modal->control_count; ++i) {
        if (modal->controls[i] == control) {
            memmove(&modal->controls[i], &modal->controls[i + 1U],
                    (modal->control_count - i - 1U) * sizeof(*modal->controls));
            --modal->control_count;
            control->modal = NULL;
            if (modal->initial_focus == control) {
                modal->initial_focus = NULL;
            }
            sulfur_ui_control_invalidate(control);
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_clear_controls(sulfur_ui_modal *modal)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0U; i < modal->control_count; ++i)
        modal->controls[i]->modal = NULL;
    modal->control_count = 0U;
    modal->initial_focus = NULL;
    sulfur_ui_mark_dirty(modal->context);
    sulfur_ui_notify_dirty(modal->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_reposition(sulfur_ui_modal *modal)
{
    return modal == NULL ? SULFUR_STATUS_INVALID_ARGUMENT : modal_reposition(modal);
}

sulfur_status sulfur_ui_modal_set_render(sulfur_ui_modal *modal,
    sulfur_ui_modal_render_fn render, void *user)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    modal->render = render;
    modal->render_user = user;
    sulfur_ui_mark_dirty(modal->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_set_svg(sulfur_ui_modal *modal,
    const sulfur_svg *document, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    if (modal == NULL || document == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    return sulfur_ui_skin_replace(modal->context, &modal->skin,
        document, NULL, NULL, sizing, nine_slice);
}

sulfur_status sulfur_ui_modal_set_svg_memory(sulfur_ui_modal *modal,
    const void *data, size_t byte_count, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    if (modal == NULL || data == NULL || byte_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_memory(data, byte_count, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? sulfur_ui_skin_replace(modal->context, &modal->skin,
            document, document, NULL, sizing, nine_slice) : status;
}

sulfur_status sulfur_ui_modal_set_svg_file(sulfur_ui_modal *modal,
    const char *path, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    if (modal == NULL || path == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_file(path, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? sulfur_ui_skin_replace(modal->context, &modal->skin,
            document, document, NULL, sizing, nine_slice) : status;
}

bool sulfur_ui_modal_allows_focus(const sulfur_ui_context *context, const sulfur_ui_control *control)
{
    const sulfur_ui_modal *membership = sulfur_ui_control_modal(control);
    if (membership != NULL && (!membership->open || membership->passive)) {
        return false;
    }
    for (size_t i = context->modal_count; i > 0U; --i) {
        const sulfur_ui_modal *modal = context->modals[i - 1U];
        if (!modal->open || !modal->blocking || modal->passive) {
            continue;
        }
        for (; membership != NULL; membership = membership->parent) {
            if (membership == modal) {
                return true;
            }
        }
        return false;
    }
    return true;
}

void sulfur_ui_modal_control_destroyed(sulfur_ui_context *context, sulfur_ui_control *control)
{
    if (control->modal != NULL) {
        (void)sulfur_ui_modal_remove_control(control->modal, control);
    }
    for (size_t i = 0U; i < context->modal_count; ++i) {
        sulfur_ui_modal *modal = context->modals[i];
        if (modal->initial_focus == control) {
            modal->initial_focus = NULL;
        }
        if (modal->anchor == control) {
            modal->anchor = NULL;
        }
        if (modal->owner == control) {
            modal->owner = NULL;
            (void)sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_OWNER);
        }
        if (modal->previous_focus == control) {
            modal->previous_focus = NULL;
        }
    }
}

static bool point_in_modal(const sulfur_ui_modal *modal, double x, double y)
{
    return modal->open && !modal->passive &&
           x >= modal->bounds.x && y >= modal->bounds.y &&
           x < modal->bounds.x + modal->bounds.width &&
           y < modal->bounds.y + modal->bounds.height;
}

sulfur_status sulfur_ui_modal_context_hit_test(sulfur_ui_context *context,
    double x, double y, bool input_only, sulfur_ui_control **control)
{
    for (size_t i = context->modal_count; i > 0U; --i) {
        sulfur_ui_modal *modal = context->modals[i - 1U];
        if (!point_in_modal(modal, x, y)) {
            continue;
        }
        sulfur_status status = sulfur_ui_hit_test_group(context, modal, x, y, input_only, control);
        if (status == SULFUR_STATUS_SUCCESS && *control != NULL &&
            !sulfur_ui_modal_allows_focus(context, *control)) {
            *control = NULL;
        }
        return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_context_handle_input(sulfur_ui_context *context,
    const sulfur_input_event *event, uint32_t code, bool controller, bool *handled)
{
    sulfur_ui_modal *top = NULL;
    for (size_t i = context->modal_count; i > 0U; --i) {
        sulfur_ui_modal *modal = context->modals[i - 1U];
        if (modal->open && !modal->passive) {
            top = modal;
            break;
        }
    }
    if (top == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (event->kind == SULFUR_INPUT_KEY_PRESSED &&
        code == context->config.bindings.escape && top->dismissal.escape) {
        *handled = true;
        return sulfur_ui_modal_close(top, SULFUR_UI_MODAL_CLOSED_ESCAPE);
    }
    bool pointer_press = event->kind == SULFUR_INPUT_BUTTON_PRESSED && !controller &&
        context->pointer_known && context->pointer_device == event->device_id &&
        context->pointer_window == event->window_id &&
        code == context->config.bindings.primary_button;
    bool touch_press = event->kind == SULFUR_INPUT_CONTACT_BEGAN;
    if (context->capture == NULL && (pointer_press || touch_press)) {
        double x = (touch_press ? event->x : context->pointer_x) - context->config.origin_x;
        double y = (touch_press ? event->y : context->pointer_y) - context->config.origin_y;
        if (!point_in_modal(top, x, y) && top->dismissal.outside_press) {
            *handled = top->dismissal.consume_outside_press;
            return sulfur_ui_modal_close(top, SULFUR_UI_MODAL_CLOSED_OUTSIDE);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_modal_panes(sulfur_pane *pane, sulfur_graphics_target *target)
{
    sulfur_status status = sulfur_pane_draw_background(pane, target);
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < pane->child_count; ++i) {
        sulfur_pane *child = pane->children[i].child.pane;
        if (child != NULL && sulfur_pane_layout_visible(child)) {
            status = draw_modal_panes(child, target);
        }
    }
    return status;
}

sulfur_status sulfur_ui_modal_context_render(sulfur_ui_context *context,
    sulfur_graphics_target *target, double scale)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < context->modal_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_modal *modal = context->modals[i];
        if (!modal->open) {
            continue;
        }
        if (modal->blocking && modal->appearance.dim_background) {
            status = sulfur_graphics_fill_rect(target, 0.0f, 0.0f,
                (float)context->config.width, (float)context->config.height,
                modal->appearance.dim_color);
        }
        if (status == SULFUR_STATUS_SUCCESS && modal->appearance.background.alpha > 0.0f) {
            status = sulfur_graphics_fill_rounded_rect(target,
                (float)modal->bounds.x, (float)modal->bounds.y,
                (float)modal->bounds.width, (float)modal->bounds.height,
                (float)modal->appearance.corner_radius, modal->appearance.background);
        }
        if (status == SULFUR_STATUS_SUCCESS && modal->appearance.border_thickness > 0.0 &&
            modal->appearance.border.alpha > 0.0f) {
            status = sulfur_graphics_stroke_rect(target,
                (float)modal->bounds.x, (float)modal->bounds.y,
                (float)modal->bounds.width, (float)modal->bounds.height,
                (float)modal->appearance.border_thickness, modal->appearance.border);
        }
        if (status == SULFUR_STATUS_SUCCESS && modal->skin.document != NULL) {
            status = sulfur_ui_skin_draw(context, &modal->skin, modal->bounds, target, scale,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
        }
        if (status == SULFUR_STATUS_SUCCESS && modal->render != NULL) {
            modal->render(modal, target, scale, modal->render_user);
        }
        if (status == SULFUR_STATUS_SUCCESS && modal->layout_pane != NULL) {
            status = draw_modal_panes(modal->layout_pane, target);
        }
        for (size_t j = 0U; status == SULFUR_STATUS_SUCCESS && j < context->control_count; ++j) {
            sulfur_ui_control *control = context->controls[j];
            if (sulfur_ui_control_modal(control) == modal) {
                status = sulfur_ui_render_control(control, target, scale);
            }
        }
    }
    return status;
}

void sulfur_ui_modal_context_destroy(sulfur_ui_context *context)
{
    while (context->modal_count != 0U)
        sulfur_ui_modal_destroy(context->modals[context->modal_count - 1U]);
    free(context->modals);
}
