#define _XOPEN_SOURCE 700

#include "ui/ui_internal.h"

#include <errno.h>
#include <float.h>
#ifdef _WIN32
#include "platform/platform_internal.h"
#else
#include <dirent.h>
#include <sys/stat.h>
#endif
#include "input/input_codes.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

const sulfur_event_type sulfur_ui_modal_event_type = {
    .size = sizeof(sulfur_ui_modal_event),
};

const sulfur_event_type sulfur_ui_modal_result_event_type = {.size = sizeof(sulfur_ui_modal_result_event)};

typedef struct modal_action {
    uint64_t id;
    sulfur_ui_control *control;
    bool cancel, closes;
} modal_action;

typedef struct file_selector file_selector;
static sulfur_status selector_open(file_selector *selector);
static void selector_stop(file_selector *selector);
static void selector_destroy(file_selector *selector);
static sulfur_status selector_action(file_selector *selector, uint64_t id);

enum { COLOR_HEX, COLOR_RED, COLOR_GREEN, COLOR_BLUE, COLOR_ALPHA, COLOR_FIELDS };
typedef struct color_selector {
    sulfur_ui_modal *modal;
    sulfur_graphics_color current, draft;
    double hue, saturation, value;
    sulfur_pane *visual, *values, *tracks[2], *comparison, *rows[COLOR_FIELDS];
    sulfur_ui_control *plane, *preview, *confirm, *message;
    sulfur_ui_control *track_labels[2], *preview_labels[2], *labels[COLOR_FIELDS];
    sulfur_ui_slider *sliders[2];
    sulfur_ui_text_field *fields[COLOR_FIELDS];
    sulfur_event_subscription subscription;
} color_selector;
static sulfur_status color_open(color_selector *picker);
static void color_destroy(color_selector *picker);
static sulfur_status color_edit(color_selector *picker, size_t index);

static sulfur_status calendar_key(sulfur_ui_datetime_selector *picker, uint32_t code, bool *handled);

typedef struct sulfur_ui_modal_variation {
    file_selector *selector;
    color_selector *color;
    sulfur_ui_datetime_selector *calendar;
    sulfur_ui_modal_variant_configuration config;
    bool themed_background;
    sulfur_pane *header, *body, *footer, *anchor_pane, *slot;
    sulfur_pane_lifetime anchor_watch;
    sulfur_ui_control *title, *label, *grip;
    modal_action *actions;
    size_t action_count, action_capacity;
    sulfur_event_subscription subscription;
    sulfur_event_timer delay_timer, timeout_timer, animation_timer;
    uint64_t deadline, remaining, animation_since;
    unsigned pending;
    sulfur_ui_modal_close_reason close_reason;
    sulfur_ui_rect drag_bounds;
    double drag_x, drag_y;
    bool hover_open, anchor_required, entering, exiting, interacting, resize;
} sulfur_ui_modal_variation;

static void variation_destroy(sulfur_ui_modal *modal);
static void variation_closed(sulfur_ui_modal *modal);
static void variation_opened(sulfur_ui_modal *modal);
static void cancel_timer(sulfur_ui_modal *modal, sulfur_event_timer *timer);
static sulfur_status variation_open_after(sulfur_ui_modal *modal, unsigned pending, uint64_t time);
static sulfur_status modal_result(sulfur_ui_modal *modal, uint64_t id, sulfur_ui_modal_close_reason reason);
static void unwatch_anchor_pane(sulfur_ui_modal_variation *variation);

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
            variation_closed(child);
            if (child->closed != NULL) {
                child->closed(child, child->lifecycle_user);
            }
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
        double available = modal->boundary.restrict_dimensions ? right - left : INFINITY;
        if (modal->max_width > 0) available = fmin(available, modal->max_width);
        double inner = fmax(0, available - 2 * border - padding.left - padding.right);
        if (modal->variation && width > inner) {
            sulfur_pane *footer = modal->variation->footer;
            if (footer) {
                double natural, original;
                status = sulfur_pane_measure(footer, &natural, &original);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                double wrapped = original;
                status = sulfur_pane_wrapped_height(footer, inner, &wrapped);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                height += wrapped - original;
            }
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
    if (modal->boundary.restrict_dimensions) {
        width = fmin(width, fmax(0, right - left));
        height = fmin(height, fmax(0, bottom - top));
    }
    if (modal->max_width > 0.0) width = fmin(width, modal->max_width);
    if (modal->max_height > 0.0) height = fmin(height, modal->max_height);

    double x = modal->bounds.x;
    double y = modal->bounds.y;
    if (modal->position == SULFUR_UI_MODAL_CENTERED) {
        x = left + (modal->context->config.width - width) * 0.5;
        y = top + (modal->context->config.height - height) * 0.5;
    } else if (modal->position == SULFUR_UI_MODAL_POINTER) {
        double px = modal->context->pointer_known ? modal->context->pointer_x - modal->context->config.origin_x : left;
        double py = modal->context->pointer_known ? modal->context->pointer_y - modal->context->config.origin_y : top;
        x = px + modal->offset_x;
        y = py + modal->offset_y;
    } else if (modal->position == SULFUR_UI_MODAL_ANCHORED) {
        sulfur_ui_rect a = modal->anchor != NULL
            ? modal->anchor->bounds : modal->anchor_rect;
        if (modal->variation != NULL && modal->variation->anchor_pane != NULL) {
            sulfur_layout_rect anchor;
            sulfur_status status = sulfur_pane_get_layout_bounds(modal->variation->anchor_pane, &anchor, NULL);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            a = (sulfur_ui_rect){anchor.x, anchor.y, anchor.width, anchor.height};
        }
        modal->positioned_anchor = a;
        if (modal->anchor != NULL && modal->anchor->modal != NULL &&
            modal->anchor->layout_parent == NULL) {
            a.x += modal->anchor->modal->bounds.x;
            a.y += modal->anchor->modal->bounds.y;
        }
        sulfur_ui_modal_side side = modal->side;
        if (modal->fit_anchor_space && modal->context->rtl && side == SULFUR_UI_MODAL_RIGHT)
            side = SULFUR_UI_MODAL_LEFT;
        if (modal->fit_anchor_space && (side == SULFUR_UI_MODAL_BELOW || side == SULFUR_UI_MODAL_ABOVE)) {
            width = fmin(fmax(width, a.width), right - left);
            double above = fmax(0.0, a.y - modal->spacing - top);
            double below = fmax(0.0, bottom - a.y - a.height - modal->spacing);
            double preferred = side == SULFUR_UI_MODAL_BELOW ? below : above;
            double alternate = side == SULFUR_UI_MODAL_BELOW ? above : below;
            if (modal->boundary.flip && height > preferred && alternate > preferred) {
                side = side == SULFUR_UI_MODAL_BELOW ? SULFUR_UI_MODAL_ABOVE : SULFUR_UI_MODAL_BELOW;
                preferred = alternate;
            }
            height = fmin(height, preferred);
        } else if (modal->fit_anchor_space) {
            double before = fmax(0.0, a.x - modal->spacing - left);
            double after = fmax(0.0, right - a.x - a.width - modal->spacing);
            double preferred = side == SULFUR_UI_MODAL_RIGHT ? after : before;
            double alternate = side == SULFUR_UI_MODAL_RIGHT ? before : after;
            if (modal->boundary.flip && width > preferred && alternate > preferred) {
                side = side == SULFUR_UI_MODAL_RIGHT ? SULFUR_UI_MODAL_LEFT : SULFUR_UI_MODAL_RIGHT;
                preferred = alternate;
            }
            width = fmin(width, preferred);
        }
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
        if (modal->context->rtl && (side == SULFUR_UI_MODAL_ABOVE || side == SULFUR_UI_MODAL_BELOW))
            desired_x = 2 * a.x + a.width - width - desired_x;
        desired_x += modal->offset_x;
        desired_y += modal->offset_y;

        if (modal->boundary.flip) {
            if (!modal->fit_anchor_space && side == SULFUR_UI_MODAL_BELOW && desired_y + height > bottom) {
                side = SULFUR_UI_MODAL_ABOVE;
                desired_y = a.y - height - modal->spacing;
            } else if (!modal->fit_anchor_space && side == SULFUR_UI_MODAL_ABOVE && desired_y < top) {
                side = SULFUR_UI_MODAL_BELOW;
                desired_y = a.y + a.height + modal->spacing;
            } else if (!modal->fit_anchor_space && side == SULFUR_UI_MODAL_RIGHT && desired_x + width > right) {
                side = SULFUR_UI_MODAL_LEFT;
                desired_x = a.x - width - modal->spacing;
            } else if (!modal->fit_anchor_space && side == SULFUR_UI_MODAL_LEFT && desired_x < left) {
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
            (sulfur_layout_rect){x + border + (modal->context->rtl ? padding.right : padding.left), y + border + padding.top,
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
    if (modal->open) {
        (void)sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_OWNER);
    }
    variation_destroy(modal);
    for (size_t i = 0U; i < modal->control_count; ++i) {
        modal->controls[i]->modal = NULL;
        sulfur_ui_control_location_changed(modal->controls[i]);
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
    if (modal->destroyed != NULL) {
        modal->destroyed(modal->lifecycle_user);
    }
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
        modal->layout_pane->layout_modal = modal;
        status = modal_reposition(modal);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    *pane = modal->layout_pane;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_ui_modal *sulfur_ui_pane_modal(const sulfur_pane *pane)
{
    for (; pane != NULL; pane = pane->parent) {
        if (pane->layout_modal != NULL) {
            return pane->layout_modal;
        }
    }
    return NULL;
}

sulfur_ui_modal *sulfur_ui_control_modal(const sulfur_ui_control *control)
{
    if (control->viewport_owner != NULL) {
        return sulfur_ui_control_modal(control->viewport_owner);
    }
    return control->modal != NULL ? control->modal : sulfur_ui_pane_modal(control->layout_parent);
}

uint64_t sulfur_ui_modal_id(const sulfur_ui_modal *modal)
{
    return modal == NULL ? 0U : modal->id;
}

bool sulfur_ui_modal_is_open(const sulfur_ui_modal *modal)
{
    return modal != NULL && modal->open;
}

bool sulfur_ui_modal_is_drawing(const sulfur_ui_modal *modal)
{
    return modal->open || (modal->variation != NULL && modal->variation->exiting);
}

static sulfur_status modal_open_now(sulfur_ui_modal *modal)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (modal->open) return SULFUR_STATUS_SUCCESS;
    sulfur_ui_context *context = modal->context;
    ++context->operation_depth;
    if (modal->variation != NULL) {
        sulfur_ui_modal_variation *v = modal->variation;
        sulfur_status status = v->color != NULL ? color_open(v->color)
            : v->selector != NULL ? selector_open(v->selector) : SULFUR_STATUS_SUCCESS;
        if (status != SULFUR_STATUS_SUCCESS) {
            --context->operation_depth;
            sulfur_ui_notify_dirty(context);
            return status;
        }
    }
    modal->previous_focus = context->focused;
    modal->open = true;
    sulfur_status layout = modal_reposition(modal);
    if (layout != SULFUR_STATUS_SUCCESS) {
        modal->open = false;
        if (modal->variation != NULL) {
            selector_stop(modal->variation->selector);
        }
        --context->operation_depth;
        sulfur_ui_notify_dirty(context);
        return layout;
    }
    if (modal->dropdown_chain || modal->variation != NULL) {
        size_t position = 0U;
        while (context->modals[position] != modal) {
            ++position;
        }
        memmove(&context->modals[position], &context->modals[position + 1U],
            (context->modal_count - position - 1U) * sizeof(*context->modals));
        context->modals[context->modal_count - 1U] = modal;
    }
    if (!modal->passive && (modal->blocking ||
        (modal->variation != NULL && modal->variation->config.acquire_focus))) {
        if (modal->blocking && context->capture != NULL && !sulfur_ui_modal_allows_focus(context, context->capture)) {
            (void)sulfur_ui_control_cancel(context->capture, 0U);
        }
        sulfur_ui_control *initial = modal->keep_owner_focus ? modal->owner : modal->initial_focus;
        if (initial == NULL ||
            sulfur_ui_focus_control(context, initial, true) != SULFUR_STATUS_SUCCESS) {
            if (modal->blocking) {
                (void)sulfur_ui_focus_control(context, NULL, false);
                (void)sulfur_ui_focus_next(context, false);
            } else {
                for (size_t i = 0; i < context->control_count; ++i) {
                    sulfur_ui_control *candidate = context->controls[i];
                    if (sulfur_ui_control_modal(candidate) == modal && sulfur_ui_can_focus(context, candidate)) {
                        (void)sulfur_ui_focus_control(context, candidate, true);
                        break;
                    }
                }
            }
        }
    }
    variation_opened(modal);
    sulfur_status status = modal_queue(modal, SULFUR_UI_MODAL_OPENED,
        SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC, 0U);
    sulfur_ui_mark_dirty(context);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

static sulfur_status modal_close_now(sulfur_ui_modal *modal,
                                    sulfur_ui_modal_close_reason reason)
{
    if (modal == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (!modal->open) return SULFUR_STATUS_SUCCESS;
    sulfur_ui_context *context = modal->context;
    ++context->operation_depth;
    bool restore = modal->variation == NULL || modal->blocking ||
        (context->focused != NULL && sulfur_ui_control_modal(context->focused) == modal);
    modal_close_children(modal, reason, 0U);
    modal->open = false;
    variation_closed(modal);
    if (modal->closed != NULL) {
        modal->closed(modal, modal->lifecycle_user);
    }
    for (size_t i = 0U; i < context->control_count; ++i) {
        sulfur_ui_control *control = context->controls[i];
        if (control->ops->hidden != NULL && sulfur_ui_control_modal(control) == modal) {
            control->ops->hidden(control);
        }
    }
    if (context->capture != NULL && !sulfur_ui_modal_allows_focus(context, context->capture)) {
        (void)sulfur_ui_control_cancel(context->capture, 0U);
    }
    if (restore && modal->previous_focus != NULL &&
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

sulfur_status sulfur_ui_modal_open(sulfur_ui_modal *modal)
{
    if (modal == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (modal->variation != NULL) {
        if (modal->open && modal->variation->pending == 2U) {
            cancel_timer(modal, &modal->variation->delay_timer);
            modal->variation->pending = 0;
        } else if (!modal->open && modal->variation->config.open_delay_ns != 0) {
            return variation_open_after(modal, 1U, modal->variation->config.open_delay_ns);
        }
    }
    return modal_open_now(modal);
}

sulfur_status sulfur_ui_modal_close(sulfur_ui_modal *modal, sulfur_ui_modal_close_reason reason)
{
    if (modal == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_modal_variation *variation = modal->variation;
    if (variation != NULL) {
        if (modal->open && reason != SULFUR_UI_MODAL_CLOSED_OWNER && reason != SULFUR_UI_MODAL_CLOSED_PARENT &&
            variation->config.close_delay_ns != 0) {
            variation->close_reason = reason;
            return variation_open_after(modal, 2U, variation->config.close_delay_ns);
        }
        cancel_timer(modal, &variation->delay_timer);
        variation->pending = 0;
    }
    return modal_close_now(modal, reason);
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
    if (modal->variation != NULL) modal->variation->themed_background = false;
    sulfur_ui_mark_dirty(modal->context);
    sulfur_ui_notify_dirty(modal->context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_modal_add_control(sulfur_ui_modal *modal,
                                          sulfur_ui_control *control)
{
    if (modal == NULL || control == NULL || !sulfur_ui_selection_scope_allows(control, modal))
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
    control->modal = modal;
    sulfur_pane_detach_control(control->layout_parent, control);
    sulfur_ui_control_location_changed(control);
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
            sulfur_ui_control_location_changed(control);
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
    for (size_t i = 0U; i < modal->control_count; ++i) {
        modal->controls[i]->modal = NULL;
        sulfur_ui_control_location_changed(modal->controls[i]);
    }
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
    sulfur_ui_modal_render_function render, void *user)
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
        if (modal->keep_owner_focus && modal->owner == control) {
            return true;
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
            if (modal->variation != NULL) {
                modal->variation->anchor_required = true;
                (void)sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_OWNER);
            }
        }
        if (modal->owner == control) {
            modal->owner = NULL;
            (void)sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_OWNER);
        }
        if (modal->previous_focus == control) {
            modal->previous_focus = NULL;
        }
        sulfur_ui_modal_variation *v = modal->variation;
        if (v != NULL) {
            for (size_t j = 0; j < v->action_count; ++j) {
                if (v->actions[j].control == control) {
                    v->actions[j].control = NULL;
                }
            }
            if (v->title == control) v->title = NULL;
            if (v->label == control) v->label = NULL;
            if (v->grip == control) v->grip = NULL;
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
        if (status == SULFUR_STATUS_SUCCESS && *control == NULL && modal->variation != NULL &&
            modal->variation->config.variant == SULFUR_UI_MODAL_NOTIFICATION) {
            continue;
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
        if (modal->open && !modal->passive && (modal->blocking || modal->dismissal.escape ||
            modal->dismissal.outside_press || modal->dismissal.controller_cancel)) {
            top = modal;
            break;
        }
    }
    if (event->kind == SULFUR_INPUT_FOCUS_CHANGED && !event->focused) {
        for (size_t i = context->modal_count; i > 0U; --i) {
            sulfur_ui_modal *modal = context->modals[i - 1U];
            if (modal->open && modal->dismissal.window_lost_focus) {
                sulfur_status status = sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_OUTSIDE);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
        }
    }
    if (top == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (top->variation != NULL && top->variation->calendar != NULL &&
        (event->kind == SULFUR_INPUT_KEY_PRESSED || event->kind == SULFUR_INPUT_KEY_REPEATED)) {
        sulfur_status status = calendar_key(top->variation->calendar, code, handled);
        if (*handled || status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (event->kind == SULFUR_INPUT_KEY_PRESSED &&
        code == context->config.bindings.escape && top->dismissal.escape) {
        *handled = true;
        if (top->variation != NULL) {
            sulfur_ui_modal_variation *v = top->variation;
            for (size_t i = 0; i < v->action_count; ++i) {
                if (v->actions[i].cancel && v->actions[i].control != NULL) {
                    sulfur_status status = modal_result(top, v->actions[i].id, SULFUR_UI_MODAL_CLOSED_ESCAPE);
                    if (status != SULFUR_STATUS_SUCCESS) {
                        return status;
                    }
                    break;
                }
            }
        }
        return sulfur_ui_modal_close(top, SULFUR_UI_MODAL_CLOSED_ESCAPE);
    }
    if ((top->dropdown_chain || top->variation != NULL) && controller && event->kind == SULFUR_INPUT_BUTTON_PRESSED &&
        code == BTN_EAST && top->dismissal.controller_cancel) {
        *handled = true;
        return sulfur_ui_modal_close(top, SULFUR_UI_MODAL_CLOSED_CONTROLLER);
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
            sulfur_ui_control *anchor = top->keep_owner_focus ? top->owner
                : top->variation != NULL ? top->anchor : NULL;
            if (anchor != NULL) {
                sulfur_ui_rect owner = anchor->bounds;
                if (x >= owner.x && y >= owner.y && x < owner.x + owner.width && y < owner.y + owner.height) {
                    return SULFUR_STATUS_SUCCESS;
                }
            }
            sulfur_ui_modal *dismiss = top;
            for (; dismiss->dropdown_chain && dismiss->parent != NULL && dismiss->parent->dropdown_chain;
                dismiss = dismiss->parent) {
                if (point_in_modal(dismiss->parent, x, y)) {
                    *handled = false;
                    return sulfur_ui_modal_close(dismiss, SULFUR_UI_MODAL_CLOSED_OUTSIDE);
                }
            }
            *handled = dismiss->dismissal.consume_outside_press;
            return sulfur_ui_modal_close(dismiss, SULFUR_UI_MODAL_CLOSED_OUTSIDE);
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

static sulfur_status draw_modal_indicator(sulfur_ui_modal *modal, sulfur_graphics_target *target)
{
    sulfur_ui_rect bounds = modal->bounds, anchor = modal->positioned_anchor;
    double center_x = anchor.x + anchor.width * 0.5, center_y = anchor.y + anchor.height * 0.5;
    bool horizontal = modal->side == SULFUR_UI_MODAL_LEFT || modal->side == SULFUR_UI_MODAL_RIGHT;
    if (bounds.width < 14 || bounds.height < 14) {
        return SULFUR_STATUS_SUCCESS;
    }
    float x = (float)fmax(bounds.x + 7, fmin(bounds.x + bounds.width - 7, center_x));
    float y = (float)fmax(bounds.y + 7, fmin(bounds.y + bounds.height - 7, center_y));
    float direction = horizontal ? (center_x < bounds.x ? -1 : 1) : (center_y < bounds.y ? -1 : 1);
    x = horizontal ? (float)(direction < 0 ? bounds.x : bounds.x + bounds.width) : x;
    y = horizontal ? y : (float)(direction < 0 ? bounds.y : bounds.y + bounds.height);
    float points[] = {x - (horizontal ? 0 : 6), y - (horizontal ? 6 : 0),
        x + (horizontal ? direction * 6 : 0), y + (horizontal ? 0 : direction * 6),
        x + (horizontal ? 0 : 6), y + (horizontal ? 6 : 0)};
    sulfur_graphics_path_contour contour = {.points = points, .point_count = 3};
    return sulfur_graphics_fill_path(target, &contour, 1, SULFUR_GRAPHICS_FILL_NONZERO, modal->appearance.border);
}

sulfur_status sulfur_ui_modal_context_render(sulfur_ui_context *context,
    sulfur_graphics_target *target, double scale)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < context->modal_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_modal *modal = context->modals[i];
        if (!sulfur_ui_modal_is_drawing(modal)) {
            continue;
        }
        sulfur_ui_modal_variation *v = modal->variation;
        float clip[4];
        bool animation = v != NULL && (v->entering || v->exiting);
        bool clip_saved = false;
        if (modal->open && modal->blocking && modal->appearance.dim_background) {
            status = sulfur_graphics_fill_rect(target, 0.0f, 0.0f,
                (float)context->config.width, (float)context->config.height,
                modal->appearance.dim_color);
        }
        if (status == SULFUR_STATUS_SUCCESS && animation) {
            status = sulfur_graphics_get_clip_mapped(target, clip, clip + 1, clip + 2, clip + 3);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            clip_saved = true;
            double progress = fmin(1, (double)(sulfur_event_loop_now_nanoseconds(context->config.loop) - v->animation_since) / v->config.animation_ns);
            double visible = modal->bounds.height * (v->entering ? progress : 1 - progress);
            double top = fmax(clip[1], modal->bounds.y);
            status = sulfur_graphics_set_clip_mapped(target, clip[0], (float)top, clip[2],
                (float)fmax(0, fmin(clip[1] + clip[3], modal->bounds.y + visible) - top));
        }
        if (status == SULFUR_STATUS_SUCCESS && modal->appearance.shadow) {
            status = sulfur_graphics_fill_rounded_rect(target, (float)modal->bounds.x + 2,
                (float)modal->bounds.y + 4, (float)modal->bounds.width, (float)modal->bounds.height,
                (float)fmin(modal->appearance.corner_radius, fmin(modal->bounds.width, modal->bounds.height) * 0.5),
                (sulfur_graphics_color){0, 0, 0, 0.24f});
        }
        if (v != NULL && v->themed_background) {
            modal->appearance.background = context->theme == SULFUR_UI_THEME_DARK
                ? (sulfur_graphics_color){0.12f, 0.16f, 0.22f, 1} : (sulfur_graphics_color){0.98f, 0.98f, 0.98f, 1};
        }
        if (status == SULFUR_STATUS_SUCCESS && modal->appearance.background.alpha > 0.0f) {
            status = sulfur_graphics_fill_rounded_rect(target,
                (float)modal->bounds.x, (float)modal->bounds.y,
                (float)modal->bounds.width, (float)modal->bounds.height,
                (float)fmin(modal->appearance.corner_radius, fmin(modal->bounds.width, modal->bounds.height) * 0.5),
                modal->appearance.background);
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
        if (status == SULFUR_STATUS_SUCCESS && v != NULL && v->config.anchor_indicator &&
            modal->position == SULFUR_UI_MODAL_ANCHORED) {
            status = draw_modal_indicator(modal, target);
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
        if (clip_saved) {
            sulfur_status restored = sulfur_graphics_set_clip_mapped(target, clip[0], clip[1], clip[2], clip[3]);
            if (status == SULFUR_STATUS_SUCCESS) status = restored;
        }
    }
    return status;
}

void sulfur_ui_modal_context_destroy(sulfur_ui_context *context)
{
    while (context->modal_count != 0U)
        sulfur_ui_modal_destroy(context->modals[context->modal_count - 1U]);
    free(context->modals);
    sulfur_pane_destroy(context->notification_stack);
}

static void cancel_timer(sulfur_ui_modal *modal, sulfur_event_timer *timer)
{
    if (*timer != 0U) {
        (void)sulfur_event_loop_cancel_timer(modal->context->config.loop, *timer);
        *timer = 0U;
    }
}

static void variation_delay(void *user)
{
    sulfur_ui_modal *modal = user;
    sulfur_ui_modal_variation *v = modal->variation;
    unsigned action = v->pending;
    v->delay_timer = 0;
    v->pending = 0;
    sulfur_ui_context *context = modal->context;
    ++context->operation_depth;
    context->last_error = action == 1U ? modal_open_now(modal) : modal_close_now(modal, v->close_reason);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
}

static sulfur_status variation_open_after(sulfur_ui_modal *modal, unsigned pending, uint64_t time)
{
    sulfur_ui_modal_variation *v = modal->variation;
    if (modal->context->config.loop == NULL || time == 0U) {
        return pending == 1U ? modal_open_now(modal) : modal_close_now(modal, v->close_reason);
    }
    if (v->pending == pending) {
        return SULFUR_STATUS_SUCCESS;
    }
    cancel_timer(modal, &v->delay_timer);
    sulfur_status status = sulfur_event_loop_after(modal->context->config.loop, time, variation_delay, modal,
        &v->delay_timer);
    v->pending = status == SULFUR_STATUS_SUCCESS ? pending : 0U;
    return status;
}

static void variation_timeout(void *user)
{
    sulfur_ui_modal *modal = user;
    modal->variation->timeout_timer = 0;
    modal->variation->remaining = 0;
    sulfur_ui_context *context = modal->context;
    ++context->operation_depth;
    context->last_error = sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_TIMEOUT);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
}

static void arm_timeout(sulfur_ui_modal *modal, uint64_t time)
{
    sulfur_ui_modal_variation *v = modal->variation;
    if (time == 0U || modal->context->config.loop == NULL) {
        return;
    }
    uint64_t now = sulfur_event_loop_now_nanoseconds(modal->context->config.loop);
    v->deadline = time > UINT64_MAX - now ? UINT64_MAX : now + time;
    sulfur_status status = sulfur_event_loop_after(modal->context->config.loop, time, variation_timeout, modal,
        &v->timeout_timer);
    if (status != SULFUR_STATUS_SUCCESS) {
        modal->context->last_error = status;
    }
}

static void animation_tick(void *user)
{
    sulfur_ui_modal *modal = user;
    sulfur_ui_modal_variation *v = modal->variation;
    if (sulfur_event_loop_now_nanoseconds(modal->context->config.loop) - v->animation_since >= v->config.animation_ns) {
        cancel_timer(modal, &v->animation_timer);
        v->entering = false;
        v->exiting = false;
    }
    sulfur_ui_mark_dirty(modal->context);
    sulfur_ui_notify_dirty(modal->context);
}

static void animate_variation(sulfur_ui_modal *modal, bool entering)
{
    sulfur_ui_modal_variation *v = modal->variation;
    cancel_timer(modal, &v->animation_timer);
    v->entering = false;
    v->exiting = false;
    if (v->config.animation_ns == 0 || !modal->context->animations_enabled || modal->context->config.loop == NULL) {
        return;
    }
    v->animation_since = sulfur_event_loop_now_nanoseconds(modal->context->config.loop);
    sulfur_status status = sulfur_event_loop_every(modal->context->config.loop, UINT64_C(16000000),
        animation_tick, modal, &v->animation_timer);
    if (status == SULFUR_STATUS_SUCCESS) {
        v->entering = entering;
        v->exiting = !entering;
    } else {
        modal->context->last_error = status;
    }
}

static void variation_opened(sulfur_ui_modal *modal)
{
    if (modal->variation != NULL) {
        arm_timeout(modal, modal->variation->config.timeout_ns);
        animate_variation(modal, true);
    }
}

static void variation_closed(sulfur_ui_modal *modal)
{
    if (modal->variation != NULL) {
        sulfur_ui_modal_variation *v = modal->variation;
        cancel_timer(modal, &v->timeout_timer);
        cancel_timer(modal, &v->delay_timer);
        v->pending = 0;
        selector_stop(v->selector);
        v->remaining = 0;
        v->hover_open = false;
        animate_variation(modal, false);
        if (v->slot != NULL) {
            sulfur_pane *parent = sulfur_pane_get_parent(v->slot);
            for (size_t i = 0; parent != NULL && i < parent->child_count; ++i) {
                if (parent->children[i].child.pane == v->slot) {
                    (void)sulfur_pane_remove_child(parent, i);
                    break;
                }
            }
        }
    }
}

static void unwatch_anchor_pane(sulfur_ui_modal_variation *v)
{
    if (v->anchor_pane == NULL) {
        return;
    }
    sulfur_pane_lifetime **slot = &v->anchor_pane->lifetime;
    while (*slot != NULL && *slot != &v->anchor_watch) {
        slot = &(*slot)->next;
    }
    if (*slot != NULL) {
        *slot = v->anchor_watch.next;
    }
    v->anchor_pane = NULL;
}

static void anchor_pane_destroyed(void *user)
{
    sulfur_ui_modal *modal = user;
    sulfur_ui_context *context = modal->context;
    ++context->operation_depth;
    modal->variation->anchor_pane = NULL;
    (void)sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_OWNER);
    --context->operation_depth;
}

sulfur_status sulfur_ui_modal_set_anchor_pane(sulfur_ui_modal *modal, sulfur_pane *pane,
    sulfur_ui_modal_side side, sulfur_ui_modal_alignment alignment, double spacing)
{
    if (modal == NULL || modal->variation == NULL || pane == NULL || sulfur_ui_pane_modal(pane) == modal ||
        (pane->window != NULL && modal->context->config.window_id != pane->window->confirmed.id)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_ui_modal_set_anchor_rect(modal, (sulfur_ui_rect){0}, side, alignment, spacing, 0, 0);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_modal_variation *v = modal->variation;
        unwatch_anchor_pane(v);
        v->anchor_pane = pane;
        v->anchor_required = true;
        v->anchor_watch = (sulfur_pane_lifetime){
            .next = pane->lifetime, .destroyed = anchor_pane_destroyed, .user = modal};
        pane->lifetime = &v->anchor_watch;
    }
    return status;
}

sulfur_status sulfur_ui_card_configure(sulfur_pane *pane, sulfur_pane *header, sulfur_pane *body,
    sulfur_pane *footer, const sulfur_ui_modal_appearance *appearance)
{
    if (pane == NULL || body == NULL || pane == body || pane == header || pane == footer ||
        header == body || footer == body || (header != NULL && header == footer)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_pane_layout layout = pane->layout;
    layout.mode = SULFUR_PANE_LAYOUT_COLUMN;
    layout.gap = 6;
    if (appearance != NULL) {
        layout.padding = appearance->padding;
        double border = appearance->border_thickness;
        layout.border = (sulfur_layout_insets){border, border, border, border};
        sulfur_status status = sulfur_pane_set_appearance(pane, &(sulfur_pane_appearance){
            .background = appearance->background, .border = appearance->border,
            .radius = (float)appearance->corner_radius, .opacity = 1,
        });
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        pane->appearance_shadow = appearance->shadow;
    }
    sulfur_status status = sulfur_pane_set_layout(pane, &layout);
    sulfur_pane *regions[] = {header, body, footer};
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < 3; ++i) {
        if (regions[i] != NULL) {
            status = sulfur_pane_insert_pane(pane, regions[i], pane->child_count, &(sulfur_layout_item){
                .width = {SULFUR_LAYOUT_SIZE_FILL, 1},
                .shrink = i == 2 ? 1 : 0,
                .height = i == 1 ? (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FILL, 1} : (sulfur_layout_size){0},
            });
        }
    }
    return status;
}

static sulfur_status modal_result(sulfur_ui_modal *modal, uint64_t id, sulfur_ui_modal_close_reason reason)
{
    sulfur_ui_modal_result_event event = {.context_id = modal->context->config.context_id,
        .modal_id = modal->id, .action_id = id, .reason = reason};
    return sulfur_event_enqueue(modal->context->config.events, &sulfur_ui_modal_result_event_type, &event);
}

static sulfur_event_flow variation_action(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    sulfur_ui_modal *modal = user;
    sulfur_ui_context *context = modal->context;
    if (!modal->open || event->context_id != context->config.context_id ||
        (event->kind != SULFUR_UI_ACTIVATED && event->kind != SULFUR_UI_TEXT_CHANGED)) {
        return SULFUR_EVENT_CONTINUE;
    }
    sulfur_ui_modal_variation *v = modal->variation;
    uint64_t id = event->control_id;
    if (v->color != NULL) {
        for (size_t i = 0; i < COLOR_FIELDS; ++i) {
            if (sulfur_ui_text_field_control(v->color->fields[i])->id != id) {
                continue;
            }
            if (event->kind == SULFUR_UI_TEXT_CHANGED) {
                ++context->operation_depth;
                context->last_error = color_edit(v->color, i);
                --context->operation_depth;
                sulfur_ui_notify_dirty(context);
                return SULFUR_EVENT_CONTINUE;
            }
            id = v->color->confirm->id;
            break;
        }
    }
    if (event->kind != SULFUR_UI_ACTIVATED) {
        return SULFUR_EVENT_CONTINUE;
    }
    for (size_t i = 0; i < v->action_count; ++i) {
        modal_action action = v->actions[i];
        if (sulfur_ui_control_id(action.control) == id && action.control->enabled) {
            ++context->operation_depth;
            context->last_error = modal_result(modal, action.id, SULFUR_UI_MODAL_CLOSED_ACTION);
            if (context->last_error == SULFUR_STATUS_SUCCESS && action.closes) {
                context->last_error = sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_ACTION);
                if (context->last_error == SULFUR_STATUS_SUCCESS && v->color != NULL &&
                    action.control == v->color->confirm) {
                    v->color->current = v->color->draft;
                }
            }
            --context->operation_depth;
            sulfur_ui_notify_dirty(context);
            return SULFUR_EVENT_CONTINUE;
        }
    }
    if (v->selector != NULL) {
        ++context->operation_depth;
        sulfur_status status = selector_action(v->selector, event->control_id);
        if (status != SULFUR_STATUS_SUCCESS) {
            context->last_error = status;
        }
        --context->operation_depth;
        sulfur_ui_notify_dirty(context);
    }
    return SULFUR_EVENT_CONTINUE;
}

static const char *widget_label(const sulfur_ui_context *context, const char *label)
{
    const sulfur_ui_configuration *config = &context->config;
    const char *override = config->widget_label ? config->widget_label(label, config->widget_label_user) : NULL;
    return override ? override : label;
}

sulfur_status sulfur_ui_modal_add_action(sulfur_ui_modal *modal, uint64_t id, const char *label,
    bool default_action, bool cancel, bool closes, sulfur_ui_control **control)
{
    if (modal == NULL || modal->variation == NULL || id == 0U || label == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (control != NULL) {
        *control = NULL;
    }
    sulfur_ui_modal_variation *v = modal->variation;
    for (size_t i = 0; i < v->action_count; ++i) {
        if (v->actions[i].id == id) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (v->action_count == v->action_capacity) {
        size_t size = v->action_capacity == 0 ? 4U : v->action_capacity * 2U;
        if (size < v->action_capacity || size > SIZE_MAX / sizeof(*v->actions)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        modal_action *actions = realloc(v->actions, size * sizeof(*actions));
        if (actions == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        v->actions = actions;
        v->action_capacity = size;
    }
    sulfur_ui_context *context = modal->context;
    ++context->operation_depth;
    sulfur_ui_button *button = NULL;
    sulfur_status status = sulfur_ui_button_create(context, &button);
    sulfur_ui_control *base = sulfur_ui_button_control(button);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_text(base, label);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_pane_modal(v->footer) == modal ? sulfur_pane_insert_control(v->footer, base,
            v->footer->child_count, &(sulfur_layout_item){.shrink = 1}) : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status == SULFUR_STATUS_SUCCESS && default_action) {
        status = sulfur_ui_button_set_default(button, true);
        modal->initial_focus = base;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        v->actions[v->action_count++] = (modal_action){id, base, cancel, closes};
        if (v->config.variant == SULFUR_UI_MODAL_NOTIFICATION) {
            base->focusable = false;
        }
        if (control != NULL) {
            *control = base;
        }
    } else {
        sulfur_ui_button_destroy(button);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

static void variation_destroy(sulfur_ui_modal *modal)
{
    sulfur_ui_modal_variation *v = modal->variation;
    if (v == NULL) {
        return;
    }
    cancel_timer(modal, &v->delay_timer);
    cancel_timer(modal, &v->timeout_timer);
    cancel_timer(modal, &v->animation_timer);
    unwatch_anchor_pane(v);
    if (v->subscription != 0U) {
        (void)sulfur_event_off(modal->context->config.events, v->subscription);
    }
    modal->variation = NULL;
    selector_destroy(v->selector);
    color_destroy(v->color);
    for (size_t i = 0; i < v->action_count; ++i) {
        sulfur_ui_control_destroy(v->actions[i].control);
    }
    sulfur_ui_control_destroy(v->title);
    sulfur_ui_control_destroy(v->label);
    sulfur_ui_control_destroy(v->grip);
    sulfur_pane_destroy(v->footer);
    sulfur_pane_destroy(v->body);
    sulfur_pane_destroy(v->header);
    sulfur_pane_destroy(v->slot);
    free(v->actions);
    free(v);
}

sulfur_status sulfur_ui_modal_get_regions(sulfur_ui_modal *modal,
    sulfur_pane **header, sulfur_pane **body, sulfur_pane **footer)
{
    if (modal == NULL || modal->variation == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (header != NULL) {
        *header = modal->variation->header;
    }
    if (body != NULL) {
        *body = modal->variation->body;
    }
    if (footer != NULL) {
        *footer = modal->variation->footer;
    }
    return SULFUR_STATUS_SUCCESS;
}

typedef struct modal_grip {
    sulfur_ui_binary binary;
    sulfur_ui_modal *modal;
    bool resize;
} modal_grip;

static sulfur_status grip_render(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_visual visual = sulfur_ui_control_visual(control, false, false);
    sulfur_ui_style_values style;
    sulfur_ui_style_resolve(control->context->theme, control->style, &visual, &style);
    return sulfur_ui_content_draw(control, control->content, control->bounds,
        sulfur_ui_control_padding(control), target, scale, &style);
}

static sulfur_status grip_interact(sulfur_ui_control *control,
    const sulfur_ui_interaction *event, bool *handled)
{
    modal_grip *grip = (modal_grip *)control->binary;
    sulfur_ui_modal *modal = grip->modal;
    sulfur_ui_modal_variation *v = modal->variation;
    *handled = true;
    if (event->kind == SULFUR_UI_INTERACTION_BEGIN) {
        v->drag_bounds = modal->bounds;
        v->drag_x = event->x;
        v->drag_y = event->y;
        v->interacting = true;
        v->resize = grip->resize;
        return SULFUR_STATUS_SUCCESS;
    }
    if (!v->interacting) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (event->kind != SULFUR_UI_INTERACTION_MOVE) {
        v->interacting = false;
        return SULFUR_STATUS_SUCCESS;
    }
    double dx = event->x - v->drag_x, dy = event->y - v->drag_y;
    sulfur_ui_rect bounds = v->drag_bounds;
    if (v->resize) {
        modal->content_size = false;
        bounds.width = fmax(1, bounds.width + dx);
        bounds.height = fmax(1, bounds.height + dy);
    } else {
        bounds.x += dx;
        bounds.y += dy;
    }
    sulfur_ui_rect old = modal->bounds;
    sulfur_status status = sulfur_ui_modal_set_bounds(modal, bounds);
    if (status == SULFUR_STATUS_SUCCESS && (old.x != modal->bounds.x || old.y != modal->bounds.y)) {
        status = modal_queue(modal, SULFUR_UI_MODAL_POSITION_CHANGED, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC,
            event->timestamp);
    }
    if (status == SULFUR_STATUS_SUCCESS && (old.width != modal->bounds.width || old.height != modal->bounds.height)) {
        status = modal_queue(modal, SULFUR_UI_MODAL_SIZE_CHANGED, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC, event->timestamp);
    }
    return status;
}

static const sulfur_ui_control_ops grip_ops = {
    .destroy = sulfur_ui_binary_destroy, .release_graphics = sulfur_ui_binary_release_graphics,
    .measure = sulfur_ui_binary_measure, .render = grip_render, .interact = grip_interact,
};

static sulfur_status modal_label(sulfur_ui_modal *modal, sulfur_pane *pane, const char *text,
    const sulfur_svg *icon, bool interactive, bool resize, sulfur_ui_control **output)
{
    sulfur_ui_control *control;
    sulfur_status status;
    if (interactive) {
        modal_grip *grip = calloc(1U, sizeof(*grip));
        if (grip == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        status = sulfur_ui_binary_init(modal->context, &grip->binary, &grip_ops,
            SULFUR_UI_ROLE_GENERIC, (sulfur_ui_indicator){0}, 0);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(grip);
            return status;
        }
        grip->modal = modal;
        grip->resize = resize;
        control = &grip->binary.control;
    } else {
        status = sulfur_ui_label_create(modal->context, &control);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    control->focusable = false;
    sulfur_ui_style style;
    sulfur_ui_style_init(&style, SULFUR_UI_STYLE_FLAT);
    status = sulfur_ui_control_set_style(control, &style);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_text(control, text);
    }
    if (status == SULFUR_STATUS_SUCCESS && icon != NULL) {
        status = sulfur_ui_control_set_content_layout(control, SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_svg_icon(control, icon, 20, 20);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_alignment(control, resize ? SULFUR_UI_ALIGN_END : SULFUR_UI_ALIGN_START,
            SULFUR_UI_ALIGN_CENTER);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_control(pane, control, pane->child_count, &(sulfur_layout_item){
            .shrink = 1,
            .width = (interactive && !resize) || pane->layout.mode == SULFUR_PANE_LAYOUT_COLUMN ? (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FILL, 1}
                : (sulfur_layout_size){0},
        });
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *output = control;
    } else {
        sulfur_ui_control_destroy(control);
    }
    return status;
}

sulfur_status sulfur_ui_modal_configure(sulfur_ui_modal *modal, const sulfur_ui_modal_variant_configuration *config)
{
    if (modal == NULL || config == NULL || modal->open || modal->variation != NULL ||
        config->variant < SULFUR_UI_MODAL_TOOLTIP || config->variant > SULFUR_UI_MODAL_NOTIFICATION ||
        config->tone < SULFUR_UI_MODAL_INFORMATION || config->tone > SULFUR_UI_MODAL_CONFIRMATION ||
        (config->activation & ~(SULFUR_UI_MODAL_ON_HOVER | SULFUR_UI_MODAL_ON_FOCUS | SULFUR_UI_MODAL_ON_CLICK)) != 0U ||
        (modal->context->config.loop == NULL && (config->open_delay_ns != 0 || config->close_delay_ns != 0 ||
            config->timeout_ns != 0 || config->animation_ns != 0))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_modal_variation *v = calloc(1U, sizeof(*v));
    if (v == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_ui_context *context = modal->context;
    ++context->operation_depth;
    v->config = *config;
    v->config.title = NULL;
    v->config.text = NULL;
    v->config.icon = NULL;
    v->config.image = NULL;
    modal->variation = v;
    bool tooltip = config->variant == SULFUR_UI_MODAL_TOOLTIP;
    bool dialog = config->variant == SULFUR_UI_MODAL_DIALOG;
    bool notification = config->variant == SULFUR_UI_MODAL_NOTIFICATION;
    if (tooltip && v->config.activation == 0) {
        v->config.activation = SULFUR_UI_MODAL_ON_HOVER | SULFUR_UI_MODAL_ON_FOCUS;
    }
    modal->passive = tooltip;
    modal->blocking = dialog && config->blocking;
    modal->dismissal = (sulfur_ui_modal_dismissal){
        .outside_press = !tooltip && config->outside_press, .escape = !tooltip && !notification,
        .controller_cancel = !tooltip && !notification, .owner_destruction = true,
        .consume_outside_press = modal->blocking, .click_through = !modal->blocking,
    };
    modal->position = dialog || config->variant == SULFUR_UI_MODAL_CARD
        ? SULFUR_UI_MODAL_CENTERED : SULFUR_UI_MODAL_ANCHORED;
    modal->side = SULFUR_UI_MODAL_BELOW;
    modal->spacing = 6;
    modal->content_size = true;
    modal->appearance.padding = (sulfur_ui_insets){10, 8, 10, 8};
    modal->appearance.shadow = true;
    modal->appearance.dim_background = config->dim_background;
    /* The background follows the context's theme until the application sets an appearance. */
    v->themed_background = true;
    const sulfur_graphics_color tones[] = {
        {0.32f, 0.58f, 0.86f, 1}, {0.26f, 0.69f, 0.39f, 1}, {0.87f, 0.59f, 0.20f, 1},
        {0.87f, 0.30f, 0.35f, 1}, {0.42f, 0.56f, 0.92f, 1},
    };
    modal->appearance.border = tones[config->tone];
    sulfur_pane *root = NULL;
    sulfur_status status = sulfur_ui_modal_get_pane(modal, &root);
    sulfur_pane **regions[] = {&v->header, &v->body, &v->footer};
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < 3; ++i) {
        status = sulfur_pane_create_detached(regions[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            if (i != 0) (*regions[i])->measure_scroll_content = true;
            status = sulfur_pane_set_layout(*regions[i], &(sulfur_pane_layout){
                .mode = i == 1 ? SULFUR_PANE_LAYOUT_COLUMN : SULFUR_PANE_LAYOUT_ROW, .gap = 6,
                .wrap = i == 2, .line_gap = 4,
                .horizontal = i == 2 ? SULFUR_LAYOUT_RIGHT : SULFUR_LAYOUT_LEFT,
                .overflow = i == 0 ? SULFUR_LAYOUT_VISIBLE : SULFUR_LAYOUT_SCROLL,
            });
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_card_configure(root, v->header, v->body, v->footer, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS && (config->title != NULL || config->draggable)) {
        status = modal_label(modal, v->header, config->title == NULL ? "" : config->title, NULL,
            dialog && config->draggable, false, &v->title);
    }
    if (status == SULFUR_STATUS_SUCCESS && (config->text != NULL || config->icon != NULL || config->image != NULL)) {
        status = modal_label(modal, v->body, config->text, config->icon, false, false, &v->label);
        if (status == SULFUR_STATUS_SUCCESS && config->image != NULL && config->icon == NULL) {
            status = sulfur_ui_control_set_content_layout(v->label, SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_ui_control_set_image(v->label, config->image, config->image_region, 20, 20);
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && dialog && config->resizable) {
        status = modal_label(modal, v->footer, "↘", NULL, true, true, &v->grip);
    }
    if (status == SULFUR_STATUS_SUCCESS && notification && config->stack_notifications) {
        status = sulfur_pane_create_detached(&v->slot);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(context->config.events, &sulfur_ui_event_type,
            context->config.input_priority, variation_action, modal, &v->subscription);
    }
    if (status == SULFUR_STATUS_SUCCESS && config->close_button) {
        sulfur_ui_control *button = NULL;
        status = sulfur_ui_modal_add_action(modal, UINT64_MAX, widget_label(modal->context, "Close"), false, true, true, &button);
        if (status == SULFUR_STATUS_SUCCESS && notification) {
            button->focusable = false;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        variation_destroy(modal);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

void sulfur_ui_modal_dialog_configuration_default(sulfur_ui_modal_tone tone, sulfur_ui_modal_variant_configuration *config)
{
    if (config != NULL) {
        *config = (sulfur_ui_modal_variant_configuration){.variant = SULFUR_UI_MODAL_DIALOG, .tone = tone,
            .blocking = true, .dim_background = true, .close_button = tone != SULFUR_UI_MODAL_CONFIRMATION};
    }
}

static bool contains_point(sulfur_ui_rect box, double x, double y)
{
    return x >= box.x && y >= box.y && x < box.x + box.width && y < box.y + box.height;
}

static bool variation_anchor(sulfur_ui_modal *modal, sulfur_ui_rect *bounds)
{
    sulfur_ui_modal_variation *v = modal->variation;
    if (modal->anchor != NULL) {
        sulfur_ui_control *control = modal->anchor;
        v->anchor_required = true;
        if (!sulfur_ui_control_visible(control) || !control->enabled ||
            !sulfur_ui_modal_allows_focus(modal->context, control)) {
            return false;
        }
        *bounds = control->bounds;
        if (control->modal != NULL && control->layout_parent == NULL) {
            bounds->x += control->modal->bounds.x;
            bounds->y += control->modal->bounds.y;
        }
        return true;
    }
    if (v->anchor_pane != NULL) {
        sulfur_layout_rect rect;
        if (!sulfur_pane_layout_visible(v->anchor_pane) ||
            sulfur_pane_get_layout_bounds(v->anchor_pane, &rect, NULL) != SULFUR_STATUS_SUCCESS) {
            return false;
        }
        *bounds = (sulfur_ui_rect){rect.x, rect.y, rect.width, rect.height};
        return true;
    }
    *bounds = modal->anchor_rect;
    return !v->anchor_required;
}

static bool pointer_between(sulfur_ui_rect anchor, sulfur_ui_rect modal, double x, double y)
{
    double left = fmax(anchor.x, modal.x), right = fmin(anchor.x + anchor.width, modal.x + modal.width);
    double top = fmax(anchor.y, modal.y), bottom = fmin(anchor.y + anchor.height, modal.y + modal.height);
    if (left < right) {
        top = fmin(anchor.y + anchor.height, modal.y + modal.height);
        bottom = fmax(anchor.y, modal.y);
    } else if (top < bottom) {
        left = fmin(anchor.x + anchor.width, modal.x + modal.width);
        right = fmax(anchor.x, modal.x);
    }
    return x >= left && x < right && y >= top && y < bottom;
}

static sulfur_status notification_layout(sulfur_ui_context *context)
{
    sulfur_pane *stack = context->notification_stack;
    if (stack == NULL) {
        sulfur_status status = sulfur_pane_create_detached(&stack);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        context->notification_stack = stack;
        status = sulfur_pane_set_layout(stack, &(sulfur_pane_layout){
            .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 8, .horizontal = SULFUR_LAYOUT_RIGHT,
            .vertical = SULFUR_LAYOUT_BOTTOM, .overflow = SULFUR_LAYOUT_SCROLL,
        });
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    for (size_t i = 0; i < context->modal_count; ++i) {
        sulfur_ui_modal *modal = context->modals[i];
        sulfur_pane *slot = modal->variation == NULL ? NULL : modal->variation->slot;
        if (slot == NULL || !modal->open) {
            continue;
        }
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if (slot->parent == NULL || slot->layout_outer.width != modal->bounds.width ||
            slot->layout_outer.height != modal->bounds.height) {
            size_t index = 0;
            while (index < stack->child_count && stack->children[index].child.pane != slot) {
                ++index;
            }
            status = sulfur_pane_insert_pane(stack, slot, index, &(sulfur_layout_item){
                .width = {SULFUR_LAYOUT_SIZE_FIXED, modal->bounds.width},
                .height = {SULFUR_LAYOUT_SIZE_FIXED, modal->bounds.height},
            });
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_status status = sulfur_pane_arrange(stack, (sulfur_layout_rect){8, 8,
        fmax(0, context->config.width - 16), fmax(0, context->config.height - 16)});
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < context->modal_count; ++i) {
        sulfur_ui_modal *modal = context->modals[i];
        sulfur_pane *slot = modal->variation == NULL ? NULL : modal->variation->slot;
        if (modal->open && slot != NULL &&
            (modal->bounds.x != slot->layout_outer.x || modal->bounds.y != slot->layout_outer.y)) {
            status = sulfur_ui_modal_set_explicit_position(modal, slot->layout_outer.x, slot->layout_outer.y);
        }
    }
    return status;
}

void sulfur_ui_modal_refresh_variations(sulfur_ui_context *context, const sulfur_input_event *event)
{
    if (context->refreshing_modals) {
        return;
    }
    context->refreshing_modals = true;
    bool stack = false;
    double x = context->pointer_x - context->config.origin_x;
    double y = context->pointer_y - context->config.origin_y;
    bool pointer = context->pointer_known;
    if (event != NULL && event->kind == SULFUR_INPUT_CONTACT_ENDED) {
        x = event->x - context->config.origin_x;
        y = event->y - context->config.origin_y;
        pointer = true;
    }
    for (size_t i = 0; i < context->modal_count; ++i) {
        sulfur_ui_modal *modal = context->modals[i];
        sulfur_ui_modal_variation *v = modal->variation;
        if (v == NULL) {
            continue;
        }
        sulfur_ui_rect anchor;
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        if ((modal->parent != NULL && !modal->parent->open) || !variation_anchor(modal, &anchor)) {
            status = sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_OWNER);
            if (status != SULFUR_STATUS_SUCCESS) context->last_error = status;
            continue;
        }
        bool inside = pointer && contains_point(modal->bounds, x, y) && modal->open;
        bool on_anchor = pointer && contains_point(anchor, x, y);
        bool in_anchor_scope = modal->anchor == NULL || context->hovered == modal->anchor ||
            (event != NULL && event->kind == SULFUR_INPUT_CONTACT_ENDED);
        bool anchor_focused = modal->anchor != NULL && context->focused == modal->anchor;
        bool hover = ((v->config.activation & SULFUR_UI_MODAL_ON_HOVER) != 0U && on_anchor && in_anchor_scope) ||
            ((v->config.activation & SULFUR_UI_MODAL_ON_FOCUS) != 0U && anchor_focused);
        bool click = event != NULL && on_anchor && in_anchor_scope &&
            (v->config.activation & SULFUR_UI_MODAL_ON_CLICK) != 0U &&
            ((event->kind == SULFUR_INPUT_BUTTON_RELEASED && event->control_index == context->config.bindings.primary_button) ||
                event->kind == SULFUR_INPUT_CONTACT_ENDED);
        if (v->config.follow_pointer && pointer && (hover || modal->open) &&
            (event != NULL || !modal->open) && (modal->position != SULFUR_UI_MODAL_POINTER ||
                modal->bounds.x != x + modal->offset_x || modal->bounds.y != y + modal->offset_y)) {
            modal->position = SULFUR_UI_MODAL_POINTER;
            modal->offset_x = 12;
            modal->offset_y = 16;
            status = modal_reposition(modal);
        } else if (modal->open && modal->position == SULFUR_UI_MODAL_ANCHORED &&
            (modal->anchor == NULL || modal->anchor->modal == NULL) &&
            memcmp(&anchor, &modal->positioned_anchor, sizeof anchor) != 0) {
            status = modal_reposition(modal);
        }
        bool engaged = hover || (v->hover_open && modal->open && !modal->passive && pointer &&
            (inside || pointer_between(anchor, modal->bounds, x, y)));
        if (click) {
            v->hover_open = false;
            status = modal->open || v->pending == 1U
                ? sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC) : sulfur_ui_modal_open(modal);
        } else if (hover && !modal->open) {
            v->hover_open = true;
            status = sulfur_ui_modal_open(modal);
        } else if (engaged && v->hover_open && v->pending == 2U) {
            cancel_timer(modal, &v->delay_timer);
            v->pending = 0;
        } else if (!engaged && v->hover_open) {
            status = sulfur_ui_modal_close(modal, SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC);
            if (!modal->open) {
                v->hover_open = false;
            }
        }
        if (v->config.pause_on_hover && modal->open) {
            if (inside && v->timeout_timer != 0U) {
                uint64_t now = sulfur_event_loop_now_nanoseconds(modal->context->config.loop);
                v->remaining = v->deadline > now ? v->deadline - now : 1U;
                cancel_timer(modal, &v->timeout_timer);
            } else if (!inside && v->remaining != 0U) {
                arm_timeout(modal, v->remaining);
                v->remaining = 0;
            }
        }
        stack |= v->slot != NULL;
        if (status != SULFUR_STATUS_SUCCESS) {
            context->last_error = status;
        }
    }
    if (stack) {
        sulfur_status status = notification_layout(context);
        if (status != SULFUR_STATUS_SUCCESS) {
            context->last_error = status;
        }
    }
    context->refreshing_modals = false;
}

typedef struct selector_entry {
    char *name;
    bool directory;
} selector_entry;

struct file_selector {
    sulfur_ui_modal *modal;
    sulfur_ui_file_selector_mode mode;
    bool show_hidden, skipped_names;
    bool (*accept_file)(const char *filename, void *user);
    void *user;
    sulfur_pane *toolbar;
    sulfur_ui_control *up, *home, *go, *hidden, *confirm, *message;
    sulfur_ui_text_field *location;
    sulfur_ui_collection *list;
    sulfur_svg *folder, *file, *home_icon, *up_icon;
    sulfur_event_subscription subscription;
    char *directory, *result;
    uint64_t selected, next_id;
    selector_entry *entries;
    size_t count, capacity;
    sulfur_event_timer timer;
#ifdef _WIN32
    HANDLE stream;
    WIN32_FIND_DATAW data;
#else
    DIR *stream;
#endif
};

static char *selector_join(const char *base, const char *name)
{
    size_t length = strlen(base), size = strlen(name);
    if (size > SIZE_MAX - length - 2) {
        return NULL;
    }
    char *path = malloc(length + size + 2);
    if (path != NULL) {
        memcpy(path, base, length);
        if (length != 0 && base[length - 1] != '/') {
            path[length++] = '/';
        }
        memcpy(path + length, name, size + 1);
    }
    return path;
}

static void selector_stop(file_selector *selector)
{
    if (selector == NULL) {
        return;
    }
    cancel_timer(selector->modal, &selector->timer);
    if (selector->stream != NULL) {
#ifdef _WIN32
        FindClose(selector->stream);
#else
        closedir(selector->stream);
#endif
        selector->stream = NULL;
    }
    for (size_t i = 0; i < selector->count; ++i) {
        free(selector->entries[i].name);
    }
    free(selector->entries);
    selector->entries = NULL;
    selector->count = selector->capacity = 0;
}

static void selector_destroy(file_selector *selector)
{
    if (selector == NULL) {
        return;
    }
    selector_stop(selector);
    if (selector->subscription != 0) {
        (void)sulfur_event_off(selector->modal->context->config.events, selector->subscription);
    }
    sulfur_ui_collection_destroy(selector->list);
    sulfur_ui_text_field_destroy(selector->location);
    sulfur_ui_control_destroy(selector->up);
    sulfur_ui_control_destroy(selector->home);
    sulfur_ui_control_destroy(selector->go);
    sulfur_ui_control_destroy(selector->hidden);
    sulfur_ui_control_destroy(selector->confirm);
    sulfur_ui_control_destroy(selector->message);
    sulfur_pane_destroy(selector->toolbar);
    sulfur_svg_destroy(selector->home_icon);
    sulfur_svg_destroy(selector->up_icon);
    sulfur_svg_destroy(selector->folder);
    sulfur_svg_destroy(selector->file);
    free(selector->directory);
    free(selector->result);
    free(selector);
}

static bool selector_accepts(const file_selector *selector, const char *name)
{
    return selector->mode == SULFUR_UI_SELECT_FILE &&
        (selector->accept_file == NULL || selector->accept_file(name, selector->user));
}

static sulfur_status selector_copy_name(const char *name, char **copy)
{
    size_t length = strlen(name), copied = 0;
    char *text = malloc(length + 1);
    if (text == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    text[0] = '\0';
    bool changed;
    sulfur_status status = sulfur_input_edit_text(text, length + 1, &copied, 0, name, &changed);
    if (status != SULFUR_STATUS_SUCCESS || copied != length) {
        free(text);
        return status == SULFUR_STATUS_SUCCESS ? SULFUR_STATUS_INVALID_ARGUMENT : status;
    }
    *copy = text;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status selector_append(file_selector *selector, const char *name, bool directory)
{
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0 ||
        (!selector->show_hidden && name[0] == '.') || (!directory && !selector_accepts(selector, name))) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (selector->count == selector->capacity) {
        size_t capacity = selector->capacity == 0 ? 64 : selector->capacity * 2;
        if (capacity < selector->capacity || capacity > SIZE_MAX / sizeof(selector_entry)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        selector_entry *entries = realloc(selector->entries, capacity * sizeof(*entries));
        if (entries == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        selector->entries = entries;
        selector->capacity = capacity;
    }
    char *copy = NULL;
    sulfur_status status = selector_copy_name(name, &copy);
    if (status == SULFUR_STATUS_INVALID_ARGUMENT) {
        selector->skipped_names = true;
        return SULFUR_STATUS_SUCCESS;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    selector->entries[selector->count++] = (selector_entry){copy, directory};
    return SULFUR_STATUS_SUCCESS;
}

static int selector_compare(const void *left, const void *right)
{
    const selector_entry *a = left, *b = right;
    if (a->directory != b->directory) {
        return a->directory ? -1 : 1;
    }
    return strcmp(a->name, b->name);
}

static sulfur_status selector_item(size_t index, sulfur_ui_collection_item *item, void *user)
{
    file_selector *selector = user;
    selector_entry entry = selector->entries[index];
    *item = (sulfur_ui_collection_item){.id = ++selector->next_id, .text = entry.name,
        .value = entry.directory, .icon = entry.directory ? selector->folder : selector->file};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status selector_read(file_selector *selector, bool *finished)
{
#ifdef _WIN32
    WIN32_FIND_DATAW *data = &selector->data;
    char name[MAX_PATH * 4];
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, data->cFileName, -1, name, sizeof name, NULL, NULL) == 0) {
        return SULFUR_STATUS_ENUMERATION_FAILED;
    }
    bool directory = (data->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    bool hidden = (data->dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) != 0;
    if (!FindNextFileW(selector->stream, data)) {
        if (GetLastError() != ERROR_NO_MORE_FILES) {
            return SULFUR_STATUS_ENUMERATION_FAILED;
        }
        *finished = true;
    }
    return hidden && !selector->show_hidden ? SULFUR_STATUS_SUCCESS : selector_append(selector, name, directory);
#else
    errno = 0;
    struct dirent *entry = readdir(selector->stream);
    if (entry == NULL) {
        *finished = true;
        return errno == 0 ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_ENUMERATION_FAILED;
    }
    struct stat info;
    if (fstatat(dirfd(selector->stream), entry->d_name, &info, 0) != 0) {
        return errno == ENOENT || errno == ELOOP || errno == EACCES
            ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_ENUMERATION_FAILED;
    }
    return S_ISDIR(info.st_mode) || S_ISREG(info.st_mode)
        ? selector_append(selector, entry->d_name, S_ISDIR(info.st_mode)) : SULFUR_STATUS_SUCCESS;
#endif
}

static void selector_continue(void *user);

static sulfur_status selector_load(file_selector *selector)
{
    sulfur_event_loop *loop = selector->modal->context->config.loop;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    bool finished = false;
    for (size_t i = 0; !finished && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (loop != NULL && i == 256) {
            status = sulfur_event_loop_after(loop, 1000000, selector_continue, selector, &selector->timer);
            if (status == SULFUR_STATUS_SUCCESS) {
                return status;
            }
            break;
        }
        status = selector_read(selector, &finished);
    }
    if (status == SULFUR_STATUS_ENUMERATION_FAILED) {
        selector_stop(selector);
        return sulfur_ui_control_set_text(selector->message, "Could not read the directory. Try a different location.");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (selector->count > 1) {
            qsort(selector->entries, selector->count, sizeof(selector_entry), selector_compare);
        }
        uint64_t first = selector->next_id + 1;
        status = sulfur_ui_collection_set_model(selector->list, selector->count, selector_item, selector);
        if (status == SULFUR_STATUS_SUCCESS && selector->count != 0) {
            status = sulfur_ui_collection_scroll_to(selector->list, first);
        }
    }
    selector_stop(selector);
    bool directory = selector->mode == SULFUR_UI_SELECT_DIRECTORY;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_enabled(selector->confirm, directory);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        const char *hint = directory ? "Select the current directory or highlight a folder."
            : "Select a file or double-click a folder to open it.";
        status = sulfur_ui_control_set_text(selector->message,
            selector->skipped_names ? "Some names cannot be displayed as single-line UTF-8." : hint);
    }
    return status;
}

static void selector_continue(void *user)
{
    file_selector *selector = user;
    sulfur_ui_context *context = selector->modal->context;
    selector->timer = 0;
    ++context->operation_depth;
    sulfur_status status = selector_load(selector);
    if (status != SULFUR_STATUS_SUCCESS) {
        context->last_error = status;
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
}

#ifdef _WIN32
static char *selector_resolve(const char *path, bool *directory)
{
    wchar_t input[4096], absolute[4096];
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, input, 4096)) {
        return NULL;
    }
    DWORD length = GetFullPathNameW(input, 4096, absolute, NULL);
    if (length == 0 || length >= 4096) {
        return NULL;
    }
    DWORD attributes = GetFileAttributesW(absolute);
    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DEVICE)) {
        return NULL;
    }
    *directory = (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    for (DWORD i = 0; i < length; ++i) {
        if (absolute[i] == L'\\') {
            absolute[i] = L'/';
        }
    }
    int size = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, absolute, -1, NULL, 0, NULL, NULL);
    char *result = size > 0 ? malloc((size_t)size) : NULL;
    if (result != NULL && !WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, absolute, -1, result, size, NULL, NULL)) {
        free(result);
        return NULL;
    }
    return result;
}

static bool selector_begin(file_selector *selector, const char *directory)
{
    char *pattern = selector_join(directory, "*");
    wchar_t wide[4096];
    bool valid = pattern != NULL && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, pattern, -1, wide, 4096);
    free(pattern);
    if (!valid) {
        return false;
    }
    HANDLE stream = FindFirstFileW(wide, &selector->data);
    if (stream == INVALID_HANDLE_VALUE) {
        return false;
    }
    selector->stream = stream;
    return true;
}
#else
static char *selector_resolve(const char *path, bool *directory)
{
    struct stat info;
    if (stat(path, &info) != 0 || (!S_ISDIR(info.st_mode) && !S_ISREG(info.st_mode))) {
        return NULL;
    }
    *directory = S_ISDIR(info.st_mode);
    return realpath(path, NULL);
}

static bool selector_begin(file_selector *selector, const char *directory)
{
    selector->stream = opendir(directory);
    return selector->stream != NULL;
}
#endif

typedef enum selector_operation {
    SELECTOR_BROWSE,
    SELECTOR_OPEN_PATH,
    SELECTOR_CONFIRM,
} selector_operation;

static sulfur_status selector_visit(file_selector *selector, const char *path, selector_operation operation)
{
    bool directory = false;
    errno = 0;
    char *resolved = selector_resolve(path, &directory);
    if (resolved == NULL) {
        if (errno == ENOMEM) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        return sulfur_ui_control_set_text(selector->message, "Location unavailable. Check the path and permissions.");
    }
    bool select_directory = selector->mode == SULFUR_UI_SELECT_DIRECTORY;
    if (!directory || (operation == SELECTOR_CONFIRM && select_directory)) {
        const char *name = strrchr(resolved, '/');
        if (operation == SELECTOR_BROWSE || (!directory && !selector_accepts(selector, name ? name + 1 : resolved))) {
            free(resolved);
            return sulfur_ui_control_set_text(selector->message, "Choose a directory or a supported file.");
        }
        sulfur_status status = selector_copy_name(resolved, &selector->result);
        free(resolved);
        if (status == SULFUR_STATUS_INVALID_ARGUMENT) {
            return sulfur_ui_control_set_text(selector->message, "Cannot display this path as single-line UTF-8.");
        }
        return status == SULFUR_STATUS_SUCCESS
            ? sulfur_ui_modal_close(selector->modal, SULFUR_UI_MODAL_CLOSED_ACTION) : status;
    }
    selector_stop(selector);
    if (!selector_begin(selector, resolved)) {
        free(resolved);
        return sulfur_ui_control_set_text(selector->message, "Cannot open this directory. Check permissions.");
    }
    sulfur_status status = sulfur_ui_text_field_set_text(selector->location, resolved);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(resolved);
        selector_stop(selector);
        return status == SULFUR_STATUS_INVALID_ARGUMENT
            ? sulfur_ui_control_set_text(selector->message, "Cannot display this path as single-line UTF-8.") : status;
    }
    free(selector->directory);
    selector->directory = resolved;
    selector->skipped_names = false;
    selector->selected = 0;
    if (selector->modal->open) {
        status = sulfur_ui_collection_set_model(selector->list, 0, NULL, NULL);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_enabled(selector->confirm, false);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_text(selector->message, "Loading directory…");
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        return selector_load(selector);
    }
    selector_stop(selector);
    return status;
}

static sulfur_status selector_open(file_selector *selector)
{
    free(selector->result);
    selector->result = NULL;
    selector->selected = 0;
    sulfur_status status = sulfur_ui_control_set_enabled(selector->confirm, false);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_collection_set_model(selector->list, 0, NULL, NULL);
    }
    return status == SULFUR_STATUS_SUCCESS
        ? selector_visit(selector, selector->directory, SELECTOR_BROWSE) : status;
}

static sulfur_status selector_relative(file_selector *selector, const char *name, selector_operation operation)
{
    char *path = selector_join(selector->directory, name);
    if (path == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = selector_visit(selector, path, operation);
    free(path);
    return status;
}

static sulfur_status selector_action(file_selector *selector, uint64_t id)
{
    if (id == selector->up->id) {
        return selector_relative(selector, "..", SELECTOR_BROWSE);
    }
    if (id == selector->home->id) {
#ifdef _WIN32
        const char *home = getenv("USERPROFILE");
#else
        const char *home = getenv("HOME");
#endif
        return home == NULL ? sulfur_ui_control_set_text(selector->message, "Home directory unavailable.")
            : selector_visit(selector, home, SELECTOR_BROWSE);
    }
    if (id == selector->hidden->id) {
        selector->show_hidden = !selector->show_hidden;
        sulfur_status status = sulfur_ui_control_set_text(selector->hidden,
            widget_label(selector->modal->context, selector->show_hidden ? "Hide hidden" : "Show hidden"));
        return status == SULFUR_STATUS_SUCCESS ? selector_visit(selector, selector->directory, SELECTOR_BROWSE) : status;
    }
    const char *path = sulfur_ui_text_field_text(selector->location);
    if (id == selector->go->id || id == sulfur_ui_text_field_control(selector->location)->id ||
        (id == selector->confirm->id && strcmp(path, selector->directory) != 0)) {
        bool absolute = path[0] == '/';
#ifdef _WIN32
        absolute |= path[0] == '\\' || (path[0] != '\0' && path[1] == ':');
#endif
        return absolute ? selector_visit(selector, path, SELECTOR_OPEN_PATH)
            : selector_relative(selector, path, SELECTOR_OPEN_PATH);
    }
    if (id == selector->confirm->id && selector->confirm->enabled) {
        if (selector->selected == 0) {
            return selector_visit(selector, selector->directory, SELECTOR_CONFIRM);
        }
        sulfur_ui_collection_item item;
        sulfur_status status = sulfur_ui_collection_get_item(selector->list, selector->selected, &item);
        return status == SULFUR_STATUS_SUCCESS ? selector_relative(selector, item.text, SELECTOR_CONFIRM) : status;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_event_flow selector_selection(const void *payload, void *user)
{
    file_selector *selector = user;
    sulfur_ui_context *context = selector->modal->context;
    const sulfur_ui_collection_event *event = payload;
    if (!selector->modal->open || event->context_id != context->config.context_id ||
        event->control_id != sulfur_ui_collection_control(selector->list)->id || event->item_id == 0) {
        return SULFUR_EVENT_CONTINUE;
    }
    sulfur_ui_collection_item item;
    if (sulfur_ui_collection_get_item(selector->list, event->item_id, &item) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_EVENT_CONTINUE;
    }
    ++context->operation_depth;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (event->kind == SULFUR_UI_COLLECTION_ACTIVATED) {
        status = selector_relative(selector, item.text, SELECTOR_OPEN_PATH);
    } else if (event->kind == SULFUR_UI_COLLECTION_SELECTION_CHANGED) {
        selector->selected = event->selected ? event->item_id : 0;
        status = sulfur_ui_control_set_enabled(selector->confirm,
            event->selected || selector->mode == SULFUR_UI_SELECT_DIRECTORY);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_text_field_set_text(selector->location, selector->directory);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_text(selector->message, event->selected ? item.text : selector->directory);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        context->last_error = status;
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status selector_button(sulfur_ui_context *context, sulfur_pane *pane,
    const char *label, sulfur_ui_control **out)
{
    sulfur_ui_button *button = NULL;
    sulfur_status status = sulfur_ui_button_create(context, &button);
    if (status == SULFUR_STATUS_SUCCESS) {
        *out = sulfur_ui_button_control(button);
        status = sulfur_ui_button_set_text(button, label);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_control(pane, *out, pane->child_count, &(sulfur_layout_item){0});
    }
    return status;
}

static sulfur_status selector_navigation_button(file_selector *selector, const char *name, const char *svg,
    sulfur_svg **icon, sulfur_ui_control **button)
{
    sulfur_status status = sulfur_svg_load_memory(svg, strlen(svg), icon);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = selector_button(selector->modal->context, selector->toolbar, name, button);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_content_layout(*button, SULFUR_UI_CONTENT_IMAGE_ONLY);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_svg_icon(*button, *icon, 18, 18);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_style style;
        sulfur_ui_style_init(&style, SULFUR_UI_STYLE_STANDARD);
        style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
            .fields = SULFUR_UI_STYLE_PADDING, .values = {.padding_x = 6, .padding_y = 6},
        };
        status = sulfur_ui_control_set_style(*button, &style);
    }
    return status;
}

static sulfur_status selector_controls(file_selector *selector)
{
    static const char home[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='18' height='18'>"
        "<path fill='#5899dc' d='M0 9L9 1L18 9H16V17H11V11H7V17H2V9Z'/></svg>";
    static const char up[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='18' height='18'>"
        "<path fill='#5899dc' d='M1 9L9 1L17 9L15 11L10.5 6.5V17H7.5V6.5L3 11Z'/></svg>";
    static const char folder[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='18' height='18'>"
        "<path fill='#ca8422' d='M1 3h6l2 2h8v10H1Z'/><path fill='#f4bd50' d='M1 7h16v8H1Z'/></svg>";
    static const char file[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='18' height='18'>"
        "<path fill='#81b7eb' d='M3 1h8l4 4v12H3Z'/><path fill='#e2efff' d='M10 1v5h5Z M5 9h8v1H5Z M5 12h6v1H5Z'/></svg>";
    sulfur_ui_modal *modal = selector->modal;
    sulfur_ui_context *context = modal->context;
    sulfur_pane *body = modal->variation->body, *footer = modal->variation->footer;
    sulfur_status status = sulfur_svg_load_memory(folder, sizeof folder - 1, &selector->folder);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_memory(file, sizeof file - 1, &selector->file);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_create_detached(&selector->toolbar);
    }
    sulfur_pane *toolbar = selector->toolbar;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_layout(toolbar, &(sulfur_pane_layout){
            .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 6, .vertical = SULFUR_LAYOUT_MIDDLE});
    }
    sulfur_layout_size fill = {SULFUR_LAYOUT_SIZE_FILL, 1};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_pane(body, toolbar, 0, &(sulfur_layout_item){.width = fill});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = selector_navigation_button(selector, widget_label(context, "Home"), home, &selector->home_icon, &selector->home);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = selector_navigation_button(selector, widget_label(context, "Up"), up, &selector->up_icon, &selector->up);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_text_field_create(context, &selector->location);
    }
    sulfur_ui_control *location = sulfur_ui_text_field_control(selector->location);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_accessibility(location, widget_label(context, "Location"),
            widget_label(context, "Enter a path and press Enter"));
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_control(toolbar, location, 2, &(sulfur_layout_item){.width = fill});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = selector_button(context, toolbar, widget_label(context, "Go"), &selector->go);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = selector_button(context, toolbar, widget_label(selector->modal->context, selector->show_hidden ? "Hide hidden" : "Show hidden"),
            &selector->hidden);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_collection_create(context, &(sulfur_ui_collection_configuration){
            .item_extent = 32, .alternating = true, .allow_empty = true, .empty_text = "No matching entries",
            .activation = SULFUR_UI_COLLECTION_DOUBLE_CLICK}, &selector->list);
    }
    sulfur_ui_control *list = sulfur_ui_collection_control(selector->list);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_control(body, list, 1, &(sulfur_layout_item){.width = fill, .height = fill});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_label_create(context, &selector->message);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_alignment(selector->message, SULFUR_UI_ALIGN_START, SULFUR_UI_ALIGN_CENTER);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_control(body, selector->message, 2,
            &(sulfur_layout_item){.width = fill, .height = {SULFUR_LAYOUT_SIZE_FIXED, 30}});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_add_action(modal, 1, widget_label(modal->context, "Cancel"), false, true, true, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = selector_button(context, footer,
            widget_label(modal->context, selector->mode == SULFUR_UI_SELECT_DIRECTORY ? "Select directory" : "Open"), &selector->confirm);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_style style;
        sulfur_ui_style_init(&style, SULFUR_UI_STYLE_SUGGESTED);
        status = sulfur_ui_control_set_style(selector->confirm, &style);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_set_initial_focus(modal, list);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(context->config.events, &sulfur_ui_collection_event_type,
            context->config.input_priority, selector_selection, selector, &selector->subscription);
    }
    return status;
}

sulfur_status sulfur_ui_file_selector_create(sulfur_ui_context *context,
    const sulfur_ui_file_selector_configuration *config, sulfur_ui_modal **modal)
{
    if (context == NULL || modal == NULL || config == NULL ||
        (config->mode != SULFUR_UI_SELECT_FILE && config->mode != SULFUR_UI_SELECT_DIRECTORY)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *modal = NULL;
    sulfur_ui_modal *dialog = NULL;
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_modal_create(context, &dialog);
    if (status == SULFUR_STATUS_SUCCESS) {
        const char *title = config->mode == SULFUR_UI_SELECT_DIRECTORY ? "Select directory" : "Open file";
        status = sulfur_ui_modal_configure(dialog, &(sulfur_ui_modal_variant_configuration){
            .variant = SULFUR_UI_MODAL_DIALOG, .title = config->title == NULL ? widget_label(context, title) : config->title,
            .blocking = true, .dim_background = true});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_set_fixed_size(dialog, 720, 500);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        file_selector *selector = calloc(1, sizeof(*selector));
        if (selector == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            dialog->variation->selector = selector;
            selector->modal = dialog;
            selector->mode = config->mode;
            selector->show_hidden = config->show_hidden;
            selector->accept_file = config->accept_file;
            selector->user = config->user;
            selector->directory = strdup(config->initial_directory == NULL ? "." : config->initial_directory);
            status = selector->directory == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : selector_controls(selector);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *modal = dialog;
    } else {
        sulfur_ui_modal_destroy(dialog);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

const char *sulfur_ui_file_selector_path(const sulfur_ui_modal *modal)
{
    return modal != NULL && modal->variation != NULL && modal->variation->selector != NULL
        ? modal->variation->selector->result : NULL;
}

static const sulfur_graphics_gradient_stop color_spectrum[] = {
    {0, {1, 0, 0, 1}}, {1.f / 6, {1, 1, 0, 1}}, {2.f / 6, {0, 1, 0, 1}},
    {0.5f, {0, 1, 1, 1}}, {4.f / 6, {0, 0, 1, 1}}, {5.f / 6, {1, 0, 1, 1}}, {1, {1, 0, 0, 1}},
};

static sulfur_graphics_color color_hue(double degrees)
{
    double sector = degrees / 60;
    size_t i = (size_t)fmin(5, sector);
    float t = (float)(sector - i);
    sulfur_graphics_color a = color_spectrum[i].color, b = color_spectrum[i + 1].color;
    return (sulfur_graphics_color){a.red + t * (b.red - a.red), a.green + t * (b.green - a.green),
        a.blue + t * (b.blue - a.blue), 1};
}

static void color_to_hsv(color_selector *picker)
{
    sulfur_graphics_color c = picker->draft;
    double high = fmax(c.red, fmax(c.green, c.blue));
    double range = high - fmin(c.red, fmin(c.green, c.blue));
    picker->value = high;
    picker->saturation = high > 0 ? range / high : 0;
    if (range > 0) {
        double sector = high == c.red ? (c.green - c.blue) / range :
            high == c.green ? 2 + (c.blue - c.red) / range : 4 + (c.red - c.green) / range;
        picker->hue = (sector < 0 ? sector + 6 : sector) * 60;
    }
}

static sulfur_status color_sync(color_selector *picker, size_t editing)
{
    sulfur_graphics_color c = picker->draft;
    unsigned rgba[] = {(unsigned)lround(c.red * 255), (unsigned)lround(c.green * 255),
        (unsigned)lround(c.blue * 255), (unsigned)lround(c.alpha * 255)};
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t i = 0; i < COLOR_FIELDS && status == SULFUR_STATUS_SUCCESS; ++i) {
        if (i == editing) {
            continue;
        }
        char text[10];
        if (i == COLOR_HEX) {
            snprintf(text, sizeof text, "#%02X%02X%02X%02X", rgba[0], rgba[1], rgba[2], rgba[3]);
        } else {
            snprintf(text, sizeof text, "%u", rgba[i - 1]);
        }
        if (strcmp(text, sulfur_ui_text_field_text(picker->fields[i])) != 0) {
            status = sulfur_ui_text_field_set(picker->fields[i], text, false);
        }
    }
    double values[] = {picker->hue, c.alpha * 255};
    for (size_t i = 0; i < 2 && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_slider *slider = picker->sliders[i];
        if (!slider->dragging && slider->value != values[i]) {
            status = sulfur_ui_slider_set_value(slider, values[i], false);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && !picker->confirm->enabled) {
        status = sulfur_ui_control_set_text(picker->message, "RGBA channels 0–255");
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_enabled(picker->confirm, true);
        }
    }
    sulfur_ui_control_redraw(picker->plane);
    sulfur_ui_control_redraw(picker->preview);
    sulfur_ui_control_redraw(sulfur_ui_slider_control(picker->sliders[1]));
    return status;
}

static sulfur_status color_from_hsv(color_selector *picker)
{
    sulfur_graphics_color hue = color_hue(picker->hue);
    double chroma = picker->value * picker->saturation;
    double base = picker->value - chroma;
    picker->draft.red = (float)(base + chroma * hue.red);
    picker->draft.green = (float)(base + chroma * hue.green);
    picker->draft.blue = (float)(base + chroma * hue.blue);
    return color_sync(picker, COLOR_FIELDS);
}

static sulfur_status color_open(color_selector *picker)
{
    picker->draft = picker->current;
    picker->hue = 0;
    color_to_hsv(picker);
    return color_sync(picker, COLOR_FIELDS);
}

static bool color_parse(const char *text, size_t field, sulfur_graphics_color *color)
{
    bool hex = field == COLOR_HEX;
    if (hex && *text == '#') {
        ++text;
    }
    size_t count = strlen(text);
    if (hex ? count != 6 && count != 8 : count == 0 || count > 3) {
        return false;
    }
    uint32_t value = 0;
    for (size_t i = 0; i < count; ++i) {
        char ch = text[i];
        if (ch >= '0' && ch <= '9') {
            value = value * (hex ? 16U : 10U) + (ch - '0');
        } else if (hex && ch >= 'a' && ch <= 'f') {
            value = value * 16U + (ch - 'a' + 10);
        } else if (hex && ch >= 'A' && ch <= 'F') {
            value = value * 16U + (ch - 'A' + 10);
        } else {
            return false;
        }
    }
    if (hex) {
        if (count == 8) {
            color->alpha = (value & 255U) / 255.f;
            value >>= 8;
        }
        color->red = (value >> 16) / 255.f;
        color->green = ((value >> 8) & 255U) / 255.f;
        color->blue = (value & 255U) / 255.f;
    } else {
        if (value > 255U) {
            return false;
        }
        float *components[] = {&color->red, &color->green, &color->blue, &color->alpha};
        *components[field - 1] = value / 255.f;
    }
    return true;
}

static sulfur_status color_edit(color_selector *picker, size_t index)
{
    const char *text = sulfur_ui_text_field_text(picker->fields[index]);
    if (!color_parse(text, index, &picker->draft)) {
        sulfur_status status = sulfur_ui_control_set_enabled(picker->confirm, false);
        return status == SULFUR_STATUS_SUCCESS ? sulfur_ui_control_set_text(picker->message,
            index == COLOR_HEX ? "Use 6 or 8 hex digits" : "Enter 0–255") : status;
    }
    if (index != COLOR_ALPHA) {
        color_to_hsv(picker);
    }
    return color_sync(picker, index);
}

static sulfur_event_flow color_slider_changed(const void *payload, void *user)
{
    const sulfur_ui_slider_event *event = payload;
    color_selector *picker = user;
    sulfur_ui_context *context = picker->modal->context;
    if (!picker->modal->open || event->kind != SULFUR_UI_SLIDER_VALUE_CHANGED ||
        event->context_id != context->config.context_id) {
        return SULFUR_EVENT_CONTINUE;
    }
    for (size_t i = 0; i < 2; ++i) {
        sulfur_ui_slider *slider = picker->sliders[i];
        if (slider->control.id != event->control_id || slider->value != event->value) {
            continue;
        }
        ++context->operation_depth;
        sulfur_status status;
        if (i == 0) {
            picker->hue = event->value;
            status = color_from_hsv(picker);
        } else {
            picker->draft.alpha = (float)(event->value / 255);
            status = color_sync(picker, COLOR_FIELDS);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            context->last_error = status;
        }
        --context->operation_depth;
        sulfur_ui_notify_dirty(context);
        break;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_ui_rect color_plane_bounds(const sulfur_ui_control *control)
{
    sulfur_ui_rect b = control->bounds;
    return (sulfur_ui_rect){b.x + 8, b.y + 8, fmax(0, b.width - 16), fmax(0, b.height - 16)};
}

static sulfur_status color_interact(sulfur_ui_control *control, const sulfur_ui_interaction *event, bool *handled)
{
    *handled = true;
    if (event->kind == SULFUR_UI_INTERACTION_CANCEL || event->kind == SULFUR_UI_INTERACTION_CONTACT_CANCEL) {
        return SULFUR_STATUS_SUCCESS;
    }
    color_selector *picker = sulfur_ui_control_modal(control)->variation->color;
    sulfur_ui_rect b = color_plane_bounds(control);
    picker->saturation = sulfur_ui_axis_drag_fraction(event->x, 0, b.x, b.width);
    picker->value = 1 - sulfur_ui_axis_drag_fraction(event->y, 0, b.y, b.height);
    return color_from_hsv(picker);
}

static sulfur_status color_input(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    if (source != SULFUR_UI_SOURCE_KEYBOARD || (event->kind != SULFUR_INPUT_KEY_PRESSED &&
        event->kind != SULFUR_INPUT_KEY_REPEATED)) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_ui_input_bindings *keys = &control->context->config.bindings;
    int dx = (code == keys->right) - (code == keys->left);
    int dy = (code == keys->up) - (code == keys->down);
    if (dx == 0 && dy == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    *handled = true;
    color_selector *picker = sulfur_ui_control_modal(control)->variation->color;
    double amount = (event->modifiers & SULFUR_INPUT_MOD_SHIFT) ? 0.1 : 0.01;
    picker->saturation = fmin(1, fmax(0, picker->saturation + dx * amount));
    picker->value = fmin(1, fmax(0, picker->value + dy * amount));
    return color_from_hsv(picker);
}

static sulfur_status color_checker(sulfur_graphics_target *target, sulfur_ui_rect b)
{
    sulfur_status status = sulfur_graphics_fill_rect(target, b.x, b.y, b.width, b.height,
        (sulfur_graphics_color){0.9f, 0.9f, 0.9f, 1});
    for (double y = 0; y < b.height && status == SULFUR_STATUS_SUCCESS; y += 8) {
        for (double x = fmod(y, 16); x < b.width && status == SULFUR_STATUS_SUCCESS; x += 16) {
            status = sulfur_graphics_fill_rect(target, b.x + x, b.y + y, fmin(8, b.width - x),
                fmin(8, b.height - y), (sulfur_graphics_color){0.65f, 0.65f, 0.65f, 1});
        }
    }
    return status;
}

static sulfur_status color_track(sulfur_ui_slider *slider, sulfur_graphics_target *target,
    sulfur_ui_rect bounds, double start, double travel)
{
    color_selector *picker = sulfur_ui_control_modal(&slider->control)->variation->color;
    sulfur_graphics_gradient_description gradient = {
        .type = SULFUR_GRAPHICS_GRADIENT_LINEAR, .opacity = 1,
        .p0 = {start, bounds.y}, .p1 = {start + travel, bounds.y},
        .gradient_to_geometry = sulfur_mat3d_identity(),
        .stops = color_spectrum, .stop_count = sizeof color_spectrum / sizeof color_spectrum[0],
    };
    sulfur_graphics_gradient_stop opacity[] = {{0, picker->draft}, {1, picker->draft}};
    if (slider == picker->sliders[1]) {
        sulfur_status status = color_checker(target, bounds);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        opacity[0].color.alpha = 0;
        opacity[1].color.alpha = 1;
        gradient.stops = opacity;
        gradient.stop_count = 2;
    }
    return sulfur_graphics_fill_rect_gradient(target, bounds.x, bounds.y, bounds.width, bounds.height,
        0, &gradient);
}

static sulfur_status color_render(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    (void)scale;
    color_selector *picker = sulfur_ui_control_modal(control)->variation->color;
    sulfur_ui_rect b = control == picker->plane ? color_plane_bounds(control) : control->bounds;
    if (b.width <= 0 || b.height <= 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (control == picker->preview) {
        sulfur_graphics_color colors[] = {picker->current, picker->draft};
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        b.width = fmax(0, (b.width - 6) / 2);
        for (size_t i = 0; i < 2 && status == SULFUR_STATUS_SUCCESS; ++i) {
            if (colors[i].alpha < 1) {
                status = color_checker(target, b);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_graphics_fill_rect(target, b.x, b.y, b.width, b.height, colors[i]);
            }
            b.x += b.width + 6;
        }
        return status;
    }
    sulfur_graphics_gradient_stop corners[] = {
        {0, {1, 1, 1, 1}}, {1, color_hue(picker->hue)}, {0, {0, 0, 0, 1}}, {1, {0, 0, 0, 1}},
    };
    sulfur_graphics_gradient_description gradient = {
        .type = SULFUR_GRAPHICS_GRADIENT_BILINEAR, .opacity = 1,
        .p0 = {b.x, b.y}, .p1 = {b.x + b.width, b.y + b.height},
        .gradient_to_geometry = sulfur_mat3d_identity(), .stops = corners, .stop_count = 4,
    };
    double radius_limit = fmin(4, fmin(b.width, b.height) / 2);
    sulfur_status status = sulfur_graphics_fill_rect_gradient(target, b.x, b.y, b.width, b.height,
        radius_limit, &gradient);
    if (status == SULFUR_STATUS_SUCCESS && control->focus_visible) {
        sulfur_ui_visual state = sulfur_ui_control_visual(control, false, false);
        sulfur_ui_style_values style;
        sulfur_ui_style_resolve(control->context->theme, &(sulfur_ui_style){0}, &state, &style);
        status = sulfur_ui_draw_focus_ring(target, b, radius_limit, style.focus_width, SULFUR_UI_CORNERS_ALL, style.focus);
    }
    float x = (float)(b.x + picker->saturation * b.width);
    float y = (float)(b.y + (1 - picker->value) * b.height);
    sulfur_graphics_color marker[] = {{0, 0, 0, 1}, {1, 1, 1, 1}, picker->draft};
    marker[2].alpha = 1;
    const float radius[] = {8, 7, 5};
    for (size_t i = 0; i < 3 && status == SULFUR_STATUS_SUCCESS; ++i) {
        float r = radius[i];
        status = sulfur_graphics_fill_ellipse(target, x - r, y - r, r * 2, r * 2, marker[i]);
    }
    return status;
}

static void color_destroy(color_selector *picker)
{
    if (picker == NULL) {
        return;
    }
    if (picker->subscription != 0) {
        (void)sulfur_event_off(picker->modal->context->config.events, picker->subscription);
    }
    sulfur_ui_control_destroy(picker->plane);
    sulfur_ui_control_destroy(picker->preview);
    sulfur_ui_control_destroy(picker->message);
    for (size_t i = 0; i < 2; ++i) {
        sulfur_ui_slider_destroy(picker->sliders[i]);
        sulfur_ui_control_destroy(picker->track_labels[i]);
        sulfur_ui_control_destroy(picker->preview_labels[i]);
        sulfur_pane_destroy(picker->tracks[i]);
    }
    for (size_t i = 0; i < COLOR_FIELDS; ++i) {
        sulfur_ui_text_field_destroy(picker->fields[i]);
        sulfur_ui_control_destroy(picker->labels[i]);
        sulfur_pane_destroy(picker->rows[i]);
    }
    sulfur_pane_destroy(picker->comparison);
    sulfur_pane_destroy(picker->visual);
    sulfur_pane_destroy(picker->values);
    free(picker);
}

static const sulfur_layout_size color_fill = {SULFUR_LAYOUT_SIZE_FILL, 1};

static sulfur_status color_pane(sulfur_pane *parent, sulfur_pane **pane, sulfur_pane_layout_mode mode,
    sulfur_layout_size width, sulfur_layout_size height)
{
    sulfur_status status = sulfur_pane_create_detached(pane);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_layout(*pane, &(sulfur_pane_layout){
            .mode = mode, .gap = 6, .vertical = mode == SULFUR_PANE_LAYOUT_ROW ?
                SULFUR_LAYOUT_MIDDLE : SULFUR_LAYOUT_TOP,
            .min_width = mode == SULFUR_PANE_LAYOUT_COLUMN ? 200 : 0,
            .min_height = mode == SULFUR_PANE_LAYOUT_COLUMN ? 296 : 0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_pane(parent, *pane, parent->child_count,
            &(sulfur_layout_item){.width = width, .height = height});
    }
    return status;
}

static sulfur_status color_surface(color_selector *picker, sulfur_pane *pane, bool interactive)
{
    static const sulfur_ui_control_ops plane_ops = {
        .render = color_render, .interact = color_interact, .input = color_input,
    };
    static const sulfur_ui_control_ops preview_ops = {.render = color_render};
    sulfur_ui_control *control = calloc(1, sizeof(*control));
    if (control == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_ui_control_register(picker->modal->context, control,
        interactive ? &plane_ops : &preview_ops, SULFUR_UI_ROLE_GENERIC, (sulfur_ui_rect){0});
    if (status != SULFUR_STATUS_SUCCESS) {
        free(control);
        return status;
    }
    if (interactive) {
        picker->plane = control;
        status = sulfur_ui_control_set_accessibility(control, "Saturation and brightness",
            "Left and right adjust saturation. Up and down adjust brightness. Hold Shift for larger steps.");
    } else {
        picker->preview = control;
        status = sulfur_ui_control_set_accessibility(control, "Current and new color", NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_control(pane, control, pane->child_count, &(sulfur_layout_item){
            .width = color_fill, .height = interactive ? color_fill : (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 40}});
    }
    return status;
}

static sulfur_status color_label(sulfur_ui_context *context, sulfur_pane *row, const char *name,
    sulfur_layout_size width, sulfur_ui_control **label)
{
    sulfur_status status = sulfur_ui_label_create(context, label);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_text(*label, name);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_alignment(*label, SULFUR_UI_ALIGN_START, SULFUR_UI_ALIGN_CENTER);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_control(row, *label, row->child_count, &(sulfur_layout_item){
            .width = width, .height = {SULFUR_LAYOUT_SIZE_FIXED, 22}});
    }
    return status;
}

static sulfur_status color_controls(color_selector *picker)
{
    sulfur_ui_modal *modal = picker->modal;
    sulfur_ui_context *context = modal->context;
    sulfur_pane *body = modal->variation->body;
    sulfur_status status = sulfur_pane_set_layout(body, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 6, .padding = {0, 4, 8, 4}, .overflow = SULFUR_LAYOUT_SCROLL});
    if (status == SULFUR_STATUS_SUCCESS) {
        status = color_pane(body, &picker->visual, SULFUR_PANE_LAYOUT_COLUMN, color_fill, color_fill);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = color_surface(picker, picker->visual, true);
    }
    const sulfur_layout_size auto_size = {0};
    const sulfur_layout_size caption = {SULFUR_LAYOUT_SIZE_FIXED, 82};
    static const char handle[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='14' height='24'>"
        "<rect x='1' y='1' width='12' height='22' rx='5' fill='none' stroke='#181b20' stroke-width='2'/>"
        "<rect x='2.5' y='2.5' width='9' height='19' rx='3.5' fill='none' stroke='white' stroke-width='2'/></svg>";
    const char *tracks[] = {"Hue", "Opacity"};
    for (size_t i = 0; i < 2 && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = color_pane(picker->visual, &picker->tracks[i], SULFUR_PANE_LAYOUT_ROW, color_fill, auto_size);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = color_label(context, picker->tracks[i], widget_label(context, tracks[i]), caption, &picker->track_labels[i]);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_slider_create(context, &picker->sliders[i]);
        }
        sulfur_ui_slider *slider = picker->sliders[i];
        if (status == SULFUR_STATUS_SUCCESS) {
            slider->draw_track = color_track;
            status = sulfur_ui_slider_set_range(slider, 0, i == 0 ? 360 : 255);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_slider_set_keyboard_increment(slider, 1);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_slider_set_geometry(slider, 16, 14, 24);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_slider_set_skin_memory(slider, SULFUR_UI_SLIDER_HANDLE,
                SULFUR_UI_VISUAL_NORMAL, handle, sizeof handle - 1, NULL, SULFUR_UI_SKIN_STRETCH,
                (sulfur_ui_insets){0});
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_accessibility(&slider->control, tracks[i], NULL);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_insert_control(picker->tracks[i], &slider->control, 1,
                &(sulfur_layout_item){.width = color_fill});
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = color_pane(body, &picker->values, SULFUR_PANE_LAYOUT_COLUMN,
            (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 214}, color_fill);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = color_pane(picker->values, &picker->comparison, SULFUR_PANE_LAYOUT_ROW, color_fill, auto_size);
    }
    for (size_t i = 0; i < 2 && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = color_label(context, picker->comparison, widget_label(context, i == 0 ? "Current" : "New"), color_fill,
            &picker->preview_labels[i]);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = color_surface(picker, picker->values, false);
    }
    const char *fields[] = {"Hex", "Red", "Green", "Blue", "Alpha"};
    for (size_t i = 0; i < COLOR_FIELDS && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = color_pane(picker->values, &picker->rows[i], SULFUR_PANE_LAYOUT_ROW, color_fill, auto_size);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = color_label(context, picker->rows[i], widget_label(context, fields[i]), caption, &picker->labels[i]);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_text_field_create(context, &picker->fields[i]);
        }
        sulfur_ui_control *control = sulfur_ui_text_field_control(picker->fields[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_accessibility(control, widget_label(context, fields[i]),
                i == COLOR_HEX ? "RRGGBB or RRGGBBAA" : "0 to 255");
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_insert_control(picker->rows[i], control, 1, &(sulfur_layout_item){.width = color_fill});
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = color_label(context, picker->values, "RGBA channels 0–255", color_fill, &picker->message);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_add_action(modal, 1, widget_label(modal->context, "Cancel"), false, true, true, NULL);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_add_action(modal, 2, widget_label(modal->context, "Select color"), true, false, true, &picker->confirm);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_style style;
        sulfur_ui_style_init(&style, SULFUR_UI_STYLE_SUGGESTED);
        status = sulfur_ui_control_set_style(picker->confirm, &style);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_set_initial_focus(modal, picker->plane);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(context->config.events, &sulfur_ui_slider_event_type,
            context->config.input_priority, color_slider_changed, picker, &picker->subscription);
    }
    return status;
}

sulfur_status sulfur_ui_color_selector_create(sulfur_ui_context *context,
    const sulfur_ui_color_selector_configuration *config, sulfur_ui_modal **modal)
{
    if (context == NULL || config == NULL || modal == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *modal = NULL;
    sulfur_graphics_color c = config->initial_color;
    if (!(c.red >= 0 && c.red <= 1 && c.green >= 0 && c.green <= 1 &&
          c.blue >= 0 && c.blue <= 1 && c.alpha >= 0 && c.alpha <= 1)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    ++context->operation_depth;
    sulfur_ui_modal *dialog = NULL;
    sulfur_status status = sulfur_ui_modal_create(context, &dialog);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_configure(dialog, &(sulfur_ui_modal_variant_configuration){
            .variant = SULFUR_UI_MODAL_DIALOG, .title = config->title == NULL ? widget_label(context, "Choose color") : config->title,
            .blocking = true, .dim_background = true});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_set_fixed_size(dialog, 580, 408);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        color_selector *picker = calloc(1, sizeof(*picker));
        if (picker == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            dialog->variation->color = picker;
            picker->modal = dialog;
            picker->current = c;
            status = color_controls(picker);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *modal = dialog;
    } else {
        sulfur_ui_modal_destroy(dialog);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_color_selector_get_color(const sulfur_ui_modal *modal, sulfur_graphics_color *color)
{
    if (modal == NULL || modal->variation == NULL || modal->variation->color == NULL || color == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *color = modal->variation->color->current;
    return SULFUR_STATUS_SUCCESS;
}

enum { week_length = 7, calendar_weeks = 6, calendar_cells = week_length * calendar_weeks };

struct sulfur_ui_datetime_selector {
    sulfur_ui_context *context;
    sulfur_ui_datetime_selector *next;
    sulfur_ui_datetime_kind kind;
    sulfur_ui_datetime value, cursor;
    sulfur_pane *row, *navigation, *weekdays, *weeks[calendar_weeks];
    sulfur_ui_text_field *date, *hour, *minute;
    sulfur_ui_control *opener, *colon, *heading, *today, *arrows[4];
    sulfur_ui_control *labels[week_length], *days[calendar_cells];
    sulfur_ui_modal *calendar;
    sulfur_ui_dropdown *times;
    sulfur_svg *icon;
    sulfur_event_subscription events, choices;
    int first;
};

static int month_length(int year, int month)
{
    static const int lengths[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    bool leap = year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return lengths[month - 1] + (month == 2 && leap);
}

static bool valid_date(sulfur_ui_datetime date)
{
    return date.year >= 1 && date.year <= 9999 && date.month >= 1 && date.month <= 12 &&
        date.day >= 1 && date.day <= month_length(date.year, date.month);
}

static bool same_date(sulfur_ui_datetime a, sulfur_ui_datetime b)
{
    return a.year == b.year && a.month == b.month && a.day == b.day;
}

sulfur_ui_control *sulfur_ui_datetime_selector_control(sulfur_ui_datetime_selector *picker)
{
    return picker == NULL ? NULL : sulfur_ui_text_field_control(picker->date != NULL ? picker->date : picker->hour);
}

sulfur_status sulfur_ui_datetime_selector_get_value(const sulfur_ui_datetime_selector *picker,
    sulfur_ui_datetime *value)
{
    if (picker == NULL || value == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *value = picker->value;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status datetime_commit(sulfur_ui_datetime_selector *picker, sulfur_ui_datetime value,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    if (same_date(value, picker->value) && value.hour == picker->value.hour && value.minute == picker->value.minute) {
        return SULFUR_STATUS_SUCCESS;
    }
    picker->value = value;
    if (picker->times != NULL) {
        sulfur_ui_dropdown_set_start_item(picker->times, 1 + value.hour * 2 + value.minute / 30);
    }
    return sulfur_ui_queue(picker->context, sulfur_ui_datetime_selector_control(picker),
        SULFUR_UI_DATETIME_CHANGED, source, timestamp);
}

static sulfur_status write_date(sulfur_ui_datetime_selector *picker, sulfur_ui_datetime date)
{
    char text[32];
    (void)snprintf(text, sizeof text, "%04d-%02d-%02d", date.year, date.month, date.day);
    return sulfur_ui_text_field_set_text(picker->date, text);
}

static sulfur_status enter_date(sulfur_ui_datetime_selector *picker, const sulfur_ui_event *event)
{
    const char *digits = sulfur_ui_text_field_text(picker->date);
    sulfur_ui_datetime value = picker->value;
    if (strlen(digits) != 8 || sscanf(digits, "%4d%2d%2d", &value.year, &value.month, &value.day) != 3 ||
        !valid_date(value)) {
        return write_date(picker, picker->value);
    }
    return datetime_commit(picker, value, event->source, event->monotonic_ns);
}

static sulfur_status write_time(sulfur_ui_datetime_selector *picker, sulfur_ui_datetime value)
{
    sulfur_status status = sulfur_ui_text_field_set_value(picker->hour, value.hour);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_text_field_set_value(picker->minute, value.minute);
    }
    return status;
}

static sulfur_status normalize_datetime(sulfur_ui_datetime_kind kind, sulfur_ui_datetime *value)
{
    if (kind == SULFUR_UI_SELECT_TIME) {
        value->year = value->month = value->day = 0;
    } else if (!valid_date(*value)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (kind == SULFUR_UI_SELECT_DATE) {
        value->hour = value->minute = 0;
    } else if (value->hour < 0 || value->hour > 23 || value->minute < 0 || value->minute > 59) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_datetime_selector_set_value(sulfur_ui_datetime_selector *picker, sulfur_ui_datetime value)
{
    if (picker == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = normalize_datetime(picker->kind, &value);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_context *context = picker->context;
    ++context->operation_depth;
    if (picker->date != NULL) {
        status = write_date(picker, value);
    }
    if (status == SULFUR_STATUS_SUCCESS && picker->hour != NULL) {
        status = write_time(picker, value);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = datetime_commit(picker, value, SULFUR_UI_SOURCE_PROGRAMMATIC, 0);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

static const int month_steps[] = {-12, -1, 1, 12};

static bool move_month(sulfur_ui_datetime *date, int delta)
{
    int index = (date->year - 1) * 12 + date->month - 1 + delta;
    if (index < 0 || index >= 9999 * 12) {
        return false;
    }
    date->year = index / 12 + 1;
    date->month = index % 12 + 1;
    int last = month_length(date->year, date->month);
    if (date->day > last) {
        date->day = last;
    }
    return true;
}

static sulfur_status calendar_show(sulfur_ui_datetime_selector *picker, sulfur_ui_datetime date)
{
    static const char *const months[] = {"January", "February", "March", "April", "May", "June",
        "July", "August", "September", "October", "November", "December"};
    int years = date.year - 1;
    int elapsed = 365 * years + years / 4 - years / 100 + years / 400;
    for (int month = 1; month < date.month; ++month) {
        elapsed += month_length(date.year, month);
    }
    picker->first = elapsed % week_length;
    picker->cursor = date;
    char title[48];
    (void)snprintf(title, sizeof title, "%s %04d", months[date.month - 1], date.year);
    sulfur_status status = sulfur_ui_control_set_text(picker->heading, title);
    for (size_t i = 0; i < 4 && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_datetime neighbor = date;
        status = sulfur_ui_control_set_enabled(picker->arrows[i], move_month(&neighbor, month_steps[i]));
    }
    int last = month_length(date.year, date.month);
    for (int i = 0; i < calendar_cells && status == SULFUR_STATUS_SUCCESS; ++i) {
        int day = i - picker->first + 1;
        bool active = day > 0 && day <= last;
        sulfur_ui_control *cell = picker->days[i];
        char number[12] = "", name[64] = "";
        if (active) {
            (void)snprintf(number, sizeof number, "%d", day);
            (void)snprintf(name, sizeof name, "%d %s", day, title);
        }
        bool selected = date.year == picker->value.year && date.month == picker->value.month &&
            day == picker->value.day;
        sulfur_ui_style style;
        sulfur_ui_style_init(&style, selected ? SULFUR_UI_STYLE_SUGGESTED : SULFUR_UI_STYLE_FLAT);
        status = sulfur_ui_control_set_style(cell, &style);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_enabled(cell, active);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_text(cell, number);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_accessibility(cell, name, selected ? "Selected date" : NULL);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_control *focus = picker->days[picker->first + date.day - 1];
    return sulfur_ui_modal_is_open(picker->calendar) ? sulfur_ui_focus_control(picker->context, focus, true)
        : sulfur_ui_modal_set_initial_focus(picker->calendar, focus);
}

static sulfur_status calendar_key(sulfur_ui_datetime_selector *picker, uint32_t code, bool *handled)
{
    const sulfur_ui_input_bindings *keys = &picker->context->config.bindings;
    int delta = (code == keys->right) - (code == keys->left) +
        week_length * ((code == keys->down) - (code == keys->up));
    int months = (code == keys->page_down) - (code == keys->page_up);
    if (delta == 0 && months == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_datetime date = picker->cursor;
    for (int i = 0; i < calendar_cells; ++i) {
        if (picker->days[i] == picker->context->focused) {
            date.day = i - picker->first + 1;
            break;
        }
    }
    *handled = true;
    if (months != 0) {
        if (!move_month(&date, months)) {
            return SULFUR_STATUS_SUCCESS;
        }
    } else {
        int last = month_length(date.year, date.month);
        date.day += delta;
        if (date.day < 1) {
            if (!move_month(&date, -1)) {
                return SULFUR_STATUS_SUCCESS;
            }
            date.day += month_length(date.year, date.month);
        } else if (date.day > last) {
            date.day -= last;
            if (!move_month(&date, 1)) {
                return SULFUR_STATUS_SUCCESS;
            }
        } else {
            picker->cursor = date;
            return sulfur_ui_focus_control(picker->context, picker->days[picker->first + date.day - 1], true);
        }
    }
    return calendar_show(picker, date);
}

sulfur_status sulfur_ui_datetime_selector_open_calendar(sulfur_ui_datetime_selector *picker)
{
    if (picker == NULL || picker->calendar == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sulfur_ui_modal_is_open(picker->calendar)) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_context *context = picker->context;
    ++context->operation_depth;
    sulfur_status status = sulfur_ui_modal_set_parent(picker->calendar, sulfur_ui_control_modal(picker->opener));
    if (status == SULFUR_STATUS_SUCCESS) {
        status = enter_date(picker, &(sulfur_ui_event){.source = SULFUR_UI_SOURCE_PROGRAMMATIC});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = calendar_show(picker, picker->value);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_open(picker->calendar);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}

static sulfur_status datetime_action(sulfur_ui_datetime_selector *picker, const sulfur_ui_event *event)
{
    uint64_t id = event->control_id;
    if (event->kind == SULFUR_UI_NUMERIC_VALUE_CHANGED && picker->hour != NULL &&
        (id == picker->hour->control->id || id == picker->minute->control->id)) {
        sulfur_ui_datetime value = picker->value;
        value.hour = (int)picker->hour->numeric.value;
        value.minute = (int)picker->minute->numeric.value;
        return datetime_commit(picker, value, event->source, event->monotonic_ns);
    }
    if (picker->date == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (id == picker->date->control->id &&
        (event->kind == SULFUR_UI_ACTIVATED || event->kind == SULFUR_UI_FOCUS_LOST)) {
        return enter_date(picker, event);
    }
    if (event->kind != SULFUR_UI_ACTIVATED) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (id == picker->opener->id) {
        return sulfur_ui_datetime_selector_open_calendar(picker);
    }
    if (!sulfur_ui_modal_is_open(picker->calendar)) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_datetime date = picker->cursor;
    for (size_t i = 0; i < 4; ++i) {
        if (id == picker->arrows[i]->id) {
            return move_month(&date, month_steps[i]) ? calendar_show(picker, date) : SULFUR_STATUS_SUCCESS;
        }
    }
    if (id == picker->today->id) {
        time_t now = time(NULL);
        struct tm local;
#ifdef _WIN32
        if (localtime_s(&local, &now) != 0) {
#else
        if (localtime_r(&now, &local) == NULL) {
#endif
            return SULFUR_STATUS_INVALID_RANGE;
        }
        date.year = local.tm_year + 1900;
        date.month = local.tm_mon + 1;
        date.day = local.tm_mday;
    } else {
        int i = 0;
        while (i < calendar_cells && id != picker->days[i]->id) {
            ++i;
        }
        if (i == calendar_cells || !picker->days[i]->enabled) {
            return SULFUR_STATUS_SUCCESS;
        }
        date.day = i - picker->first + 1;
    }
    date.hour = picker->value.hour;
    date.minute = picker->value.minute;
    sulfur_status status = write_date(picker, date);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = datetime_commit(picker, date, event->source, event->monotonic_ns);
    }
    return status == SULFUR_STATUS_SUCCESS ?
        sulfur_ui_modal_close(picker->calendar, SULFUR_UI_MODAL_CLOSED_ACTION) : status;
}

static sulfur_event_flow datetime_event(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    sulfur_ui_datetime_selector *picker = user;
    sulfur_ui_context *context = picker->context;
    if (event->context_id == context->config.context_id && (event->kind == SULFUR_UI_ACTIVATED ||
        event->kind == SULFUR_UI_NUMERIC_VALUE_CHANGED || event->kind == SULFUR_UI_FOCUS_LOST)) {
        ++context->operation_depth;
        sulfur_status status = datetime_action(picker, event);
        if (status != SULFUR_STATUS_SUCCESS) {
            context->last_error = status;
        }
        --context->operation_depth;
        sulfur_ui_notify_dirty(context);
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow time_choice(const void *payload, void *user)
{
    const sulfur_ui_dropdown_event *event = payload;
    sulfur_ui_datetime_selector *picker = user;
    sulfur_ui_context *context = picker->context;
    if (event->context_id == context->config.context_id && event->kind == SULFUR_UI_DROPDOWN_ACTION &&
        event->control_id == sulfur_ui_control_id(sulfur_ui_dropdown_control(picker->times))) {
        ++context->operation_depth;
        sulfur_ui_datetime value = picker->value;
        value.hour = (int)(event->choice.value / 60);
        value.minute = (int)(event->choice.value % 60);
        sulfur_status status = write_time(picker, value);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = datetime_commit(picker, value, event->source, event->monotonic_ns);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            context->last_error = status;
        }
        --context->operation_depth;
        sulfur_ui_notify_dirty(context);
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status calendar_controls(sulfur_ui_datetime_selector *picker)
{
    sulfur_ui_context *context = picker->context;
    sulfur_status status = sulfur_ui_modal_create(context, &picker->calendar);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_modal *modal = picker->calendar;
    status = sulfur_ui_modal_configure(modal, &(sulfur_ui_modal_variant_configuration){
        .variant = SULFUR_UI_MODAL_DIALOG, .blocking = true, .dim_background = true, .outside_press = true});
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    modal->variation->calendar = picker;
    sulfur_pane *body = modal->variation->body;
    status = sulfur_ui_modal_set_fixed_size(modal, 396, 398);
    const sulfur_layout_size natural = {0};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = color_pane(body, &picker->navigation, SULFUR_PANE_LAYOUT_ROW, color_fill, natural);
    }
    static const char *const arrows[] = {"«", "‹", "›", "»"};
    static const char *const names[] = {"Previous year", "Previous month", "Next month", "Next year"};
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < 4; ++i) {
        if (i == 2) {
            status = color_label(context, picker->navigation, "", color_fill, &picker->heading);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_ui_control_set_alignment(picker->heading, SULFUR_UI_ALIGN_CENTER, SULFUR_UI_ALIGN_CENTER);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = selector_button(context, picker->navigation, arrows[i], &picker->arrows[i]);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_accessibility(picker->arrows[i], names[i], NULL);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = color_pane(body, &picker->weekdays, SULFUR_PANE_LAYOUT_ROW, color_fill, natural);
    }
    static const char *const week[] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < week_length; ++i) {
        status = color_label(context, picker->weekdays, widget_label(context, week[i]), color_fill, &picker->labels[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_alignment(picker->labels[i], SULFUR_UI_ALIGN_CENTER, SULFUR_UI_ALIGN_CENTER);
        }
    }
    for (int i = 0; status == SULFUR_STATUS_SUCCESS && i < calendar_cells; ++i) {
        sulfur_pane **row = &picker->weeks[i / week_length];
        if (i % week_length == 0) {
            status = color_pane(body, row, SULFUR_PANE_LAYOUT_ROW, color_fill, color_fill);
        }
        sulfur_ui_button *button = NULL;
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_button_create(context, &button);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            picker->days[i] = sulfur_ui_button_control(button);
            status = sulfur_pane_insert_control(*row, picker->days[i], (*row)->child_count,
                &(sulfur_layout_item){.width = color_fill, .height = color_fill});
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = selector_button(context, modal->variation->footer, widget_label(modal->context, "Today"), &picker->today);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_modal_add_action(modal, 1, widget_label(modal->context, "Cancel"), false, true, true, NULL);
    }
    return status;
}

static sulfur_status datetime_field(sulfur_ui_datetime_selector *picker, sulfur_ui_text_field **field,
    const char *label, int maximum, int initial)
{
    sulfur_status status = sulfur_ui_text_field_create(picker->context, field);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_numeric_configuration number = {.step = 1, .maximum = maximum, .value = initial, .minimum_digits = 2};
    sulfur_ui_text_field_configuration config = maximum == 0 ?
        (sulfur_ui_text_field_configuration){.digit_format = "####-##-##", .placeholder = "YYYY-MM-DD"} :
        (sulfur_ui_text_field_configuration){.numeric = &number, .max_characters = 2};
    status = sulfur_ui_text_field_configure(*field, &config);
    sulfur_ui_control *control = sulfur_ui_text_field_control(*field);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_accessibility(control, label, config.placeholder);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        bool fixed = maximum != 0 && picker->date != NULL;
        status = sulfur_pane_insert_control(picker->row, control, picker->row->child_count,
            &(sulfur_layout_item){.width = fixed ? (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 64} : color_fill});
    }
    return status;
}

static sulfur_status date_controls(sulfur_ui_datetime_selector *picker)
{
    static const char svg[] = "<svg xmlns='http://www.w3.org/2000/svg' width='18' height='18'>"
        "<path fill='none' stroke='#5899dc' stroke-width='1.7' d='M1 4H17V17H1Z M1 8H17 M5 1V6 M13 1V6'/>"
        "<path fill='#5899dc' d='M5 10H8V13H5Z M10 10H13V13H10Z'/></svg>";
    sulfur_status status = datetime_field(picker, &picker->date, "Date", 0, 0);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = write_date(picker, picker->value);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_svg_load_memory(svg, sizeof svg - 1, &picker->icon);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = selector_button(picker->context, picker->row, widget_label(picker->context, "Open calendar"), &picker->opener);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_content_layout(picker->opener, SULFUR_UI_CONTENT_IMAGE_ONLY);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_svg_icon(picker->opener, picker->icon, 18, 18);
    }
    return status == SULFUR_STATUS_SUCCESS ? calendar_controls(picker) : status;
}

static sulfur_status time_controls(sulfur_ui_datetime_selector *picker, bool shortcuts)
{
    sulfur_ui_context *context = picker->context;
    sulfur_status status = datetime_field(picker, &picker->hour, "Hour", 23, picker->value.hour);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = color_label(context, picker->row, ":", (sulfur_layout_size){SULFUR_LAYOUT_SIZE_FIXED, 8},
            &picker->colon);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_style style;
        sulfur_ui_style_init(&style, SULFUR_UI_STYLE_FLAT);
        style.states[SULFUR_UI_VISUAL_NORMAL].fields = SULFUR_UI_STYLE_PADDING;
        status = sulfur_ui_control_set_style(picker->colon, &style);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_alignment(picker->colon, SULFUR_UI_ALIGN_CENTER, SULFUR_UI_ALIGN_CENTER);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = datetime_field(picker, &picker->minute, "Minute", 59, picker->value.minute);
    }
    if (!shortcuts || status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = sulfur_ui_dropdown_create(context, SULFUR_UI_DROPDOWN_MENU, "Times", &picker->times);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_dropdown_item items[48];
        char labels[48][6];
        for (int i = 0; i < 48; ++i) {
            (void)snprintf(labels[i], sizeof labels[i], "%02d:%02d", i / 2, i % 2 * 30);
            items[i] = (sulfur_ui_dropdown_item){.id = i + 1, .value = i * 30, .label = labels[i]};
        }
        status = sulfur_ui_dropdown_set_items(picker->times, items, 48);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_ui_dropdown_set_start_item(picker->times, 1 + picker->value.hour * 2 + picker->value.minute / 30);
        status = sulfur_ui_dropdown_set_popup_height(picker->times, 248);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_insert_control(picker->row, sulfur_ui_dropdown_control(picker->times),
            picker->row->child_count, &(sulfur_layout_item){.width = {SULFUR_LAYOUT_SIZE_FIXED, 82}});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(context->config.events, &sulfur_ui_dropdown_event_type,
            context->config.input_priority, time_choice, picker, &picker->choices);
    }
    return status;
}

void sulfur_ui_datetime_selector_destroy(sulfur_ui_datetime_selector *picker)
{
    if (picker == NULL) {
        return;
    }
    sulfur_ui_context *context = picker->context;
    ++context->operation_depth;
    sulfur_ui_datetime_selector **link = &context->datetime_selectors;
    while (*link != picker) {
        link = &(*link)->next;
    }
    *link = picker->next;
    if (picker->events != 0) {
        (void)sulfur_event_off(context->config.events, picker->events);
    }
    if (picker->choices != 0) {
        (void)sulfur_event_off(context->config.events, picker->choices);
    }
    sulfur_ui_dropdown_destroy(picker->times);
    sulfur_ui_text_field_destroy(picker->minute);
    sulfur_ui_control_destroy(picker->colon);
    sulfur_ui_text_field_destroy(picker->hour);
    sulfur_ui_control_destroy(picker->today);
    for (int i = 0; i < calendar_cells; ++i) {
        sulfur_ui_control_destroy(picker->days[i]);
    }
    for (int i = 0; i < calendar_weeks; ++i) {
        sulfur_pane_destroy(picker->weeks[i]);
    }
    for (int i = 0; i < week_length; ++i) {
        sulfur_ui_control_destroy(picker->labels[i]);
    }
    sulfur_pane_destroy(picker->weekdays);
    for (size_t i = 0; i < 4; ++i) {
        sulfur_ui_control_destroy(picker->arrows[i]);
    }
    sulfur_ui_control_destroy(picker->heading);
    sulfur_pane_destroy(picker->navigation);
    sulfur_ui_modal_destroy(picker->calendar);
    sulfur_ui_control_destroy(picker->opener);
    sulfur_svg_destroy(picker->icon);
    sulfur_ui_text_field_destroy(picker->date);
    free(picker);
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
}

sulfur_status sulfur_ui_datetime_selector_create(sulfur_ui_context *context, sulfur_pane *row,
    const sulfur_ui_datetime_configuration *config, sulfur_ui_datetime_selector **selector)
{
    if (context == NULL || row == NULL || row->child_count != 0 || config == NULL || selector == NULL ||
        config->kind < SULFUR_UI_SELECT_DATE || config->kind > SULFUR_UI_SELECT_DATE_TIME) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *selector = NULL;
    sulfur_ui_datetime value = config->initial;
    sulfur_status status = normalize_datetime(config->kind, &value);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_datetime_selector *picker = calloc(1, sizeof(*picker));
    if (picker == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    ++context->operation_depth;
    picker->context = context;
    picker->next = context->datetime_selectors;
    context->datetime_selectors = picker;
    picker->value = value;
    picker->kind = config->kind;
    picker->row = row;
    status = sulfur_pane_set_layout(row, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 6, .vertical = SULFUR_LAYOUT_MIDDLE});
    if (status == SULFUR_STATUS_SUCCESS && config->kind != SULFUR_UI_SELECT_TIME) {
        status = date_controls(picker);
    }
    if (status == SULFUR_STATUS_SUCCESS && config->kind != SULFUR_UI_SELECT_DATE) {
        status = time_controls(picker, config->time_dropdown);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(context->config.events, &sulfur_ui_event_type,
            context->config.input_priority, datetime_event, picker, &picker->events);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        *selector = picker;
    } else {
        sulfur_ui_datetime_selector_destroy(picker);
    }
    --context->operation_depth;
    sulfur_ui_notify_dirty(context);
    return status;
}
