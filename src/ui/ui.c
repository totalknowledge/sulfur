#include "ui/ui_internal.h"

#include <math.h>
#include <stdlib.h>

const sulfur_event_type sulfur_ui_event_type = {.size = sizeof(sulfur_ui_event)};

void sulfur_ui_mark_dirty(sulfur_ui_context *context)
{
    context->dirty = true;
    context->notification_pending = true;
}

void sulfur_ui_notify_dirty(sulfur_ui_context *context)
{
    if (context->notification_pending) {
        context->notification_pending = false;
        if (context->config.invalidate != NULL) {
            context->config.invalidate(context->config.invalidate_user);
        }
    }
}

sulfur_status sulfur_ui_queue(sulfur_ui_context *context,
    const sulfur_ui_button *button, sulfur_ui_event_kind kind,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_event event = {
        .context_id = context->config.context_id,
        .control_id = button->control.id,
        .kind = kind,
        .source = source,
        .monotonic_ns = timestamp,
    };
    return sulfur_event_enqueue(context->config.events, &sulfur_ui_event_type,
                                &event);
}

static int compare_buttons(const void *left, const void *right)
{
    const sulfur_ui_button *a = *(sulfur_ui_button *const *)left;
    const sulfur_ui_button *b = *(sulfur_ui_button *const *)right;
    if (a->control.stacking != b->control.stacking) {
        return a->control.stacking < b->control.stacking ? -1 : 1;
    }
    return a->control.id < b->control.id ? -1 : a->control.id > b->control.id;
}

void sulfur_ui_resort(sulfur_ui_context *context)
{
    qsort(context->buttons, context->button_count, sizeof(*context->buttons),
          compare_buttons);
}

static sulfur_event_flow input_handler(const void *payload, void *user)
{
    sulfur_ui_context *context = user;
    bool handled = false;
    context->last_error = sulfur_ui_handle_input(context, payload, &handled);
    return handled ? SULFUR_EVENT_STOP : SULFUR_EVENT_CONTINUE;
}

sulfur_status sulfur_ui_context_create(const sulfur_ui_config *config,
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
    created->next_control_id = 1U;
    created->dirty = true;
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
    while (context->button_count != 0U) {
        sulfur_ui_button_destroy(context->buttons[context->button_count - 1U]);
    }
    free(context->buttons);
    if (context->quad != NULL) {
        (void)sulfur_graphics_geometry_destroy(context->quad);
    }
    free(context);
}

sulfur_status sulfur_ui_set_region(sulfur_ui_context *context,
    uint64_t window_id, double x, double y, double width, double height)
{
    if (context == NULL || !isfinite(x) || !isfinite(y) || !isfinite(width) ||
        !isfinite(height) || width <= 0.0 || height <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    context->config.window_id = window_id;
    context->config.origin_x = x;
    context->config.origin_y = y;
    context->config.width = width;
    context->config.height = height;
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
    sulfur_ui_mark_dirty(context);
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_set_graphics(sulfur_ui_context *context,
                                     sulfur_graphics_context *graphics)
{
    if (context == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (context->config.graphics == graphics) return SULFUR_STATUS_SUCCESS;
    for (size_t i = 0U; i < context->button_count; ++i) {
        sulfur_ui_button_release_resources(context->buttons[i]);
    }
    if (context->quad != NULL) {
        sulfur_status status = sulfur_graphics_geometry_destroy(context->quad);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        context->quad = NULL;
    }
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
    if (context != NULL) context->dirty = false;
}

sulfur_status sulfur_ui_last_error(const sulfur_ui_context *context)
{
    return context == NULL ? SULFUR_STATUS_INVALID_ARGUMENT : context->last_error;
}

sulfur_status sulfur_ui_hit_test(sulfur_ui_context *context, double x, double y,
                                  sulfur_ui_control **control)
{
    if (context == NULL || control == NULL || !isfinite(x) || !isfinite(y)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *control = NULL;
    if (x < 0.0 || y < 0.0 || x >= context->config.width ||
        y >= context->config.height) {
        return SULFUR_STATUS_SUCCESS;
    }
    for (size_t i = context->button_count; i > 0U; --i) {
        sulfur_ui_control *candidate = &context->buttons[i - 1U]->control;
        bool inside = false;
        sulfur_status status = sulfur_ui_hit_control(candidate,
            x - candidate->bounds.x, y - candidate->bounds.y, &inside);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (inside) {
            *control = candidate;
            break;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_cancel_button(sulfur_ui_button *button,
                                      uint64_t timestamp)
{
    sulfur_ui_context *context = button->control.context;
    bool active = context->capture == button || context->keyboard_active == button;
    if (!active) return SULFUR_STATUS_SUCCESS;
    sulfur_ui_activation_source source = context->capture == button
        ? context->capture_source : SULFUR_UI_SOURCE_KEYBOARD;
    if (context->capture == button) context->capture = NULL;
    if (context->keyboard_active == button) context->keyboard_active = NULL;
    sulfur_ui_stop_repeat(button);
    button->pressed = false;
    button->armed = false;
    button->repeated = false;
    sulfur_ui_mark_dirty(context);
    if (button->slider != NULL) {
        sulfur_status status = sulfur_ui_slider_finish(button->slider, false,
            timestamp);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return sulfur_ui_queue(context, button, SULFUR_UI_CANCELLED, source, timestamp);
}

sulfur_status sulfur_ui_activate_internal(sulfur_ui_button *button,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_context *context = button->control.context;
    if (!button->control.enabled || !button->control.visible) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (button->checkbox != NULL) {
        sulfur_status status = sulfur_ui_checkbox_activate_internal(
            button->checkbox, source, timestamp);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    if (button->toggle) {
        button->selected = !button->selected;
        sulfur_ui_mark_dirty(context);
        sulfur_status status = sulfur_ui_queue(context, button,
            SULFUR_UI_SELECTED_CHANGED, source, timestamp);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    return sulfur_ui_queue(context, button, SULFUR_UI_ACTIVATED, source, timestamp);
}

sulfur_status sulfur_ui_focus_control(sulfur_ui_context *context,
                                      sulfur_ui_control *control, bool visible)
{
    if (context == NULL || (control != NULL && (control->context != context ||
        !control->enabled || !control->visible || !control->focusable))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_button *next = control == NULL ? NULL : control->button;
    if (context->focused == next) {
        if (next != NULL && next->control.focus_visible != visible) {
            next->control.focus_visible = visible;
            sulfur_ui_mark_dirty(context);
            sulfur_ui_notify_dirty(context);
        }
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (context->focused != NULL) {
        sulfur_ui_button *old = context->focused;
        status = sulfur_ui_cancel_button(old, 0U);
        old->control.focused = false;
        old->control.focus_visible = false;
        context->focused = NULL;
        sulfur_ui_mark_dirty(context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_queue(context, old, SULFUR_UI_FOCUS_LOST,
                                     SULFUR_UI_SOURCE_KEYBOARD, 0U);
        }
    }
    if (next != NULL) {
        context->focused = next;
        next->control.focused = true;
        next->control.focus_visible = visible;
        sulfur_ui_mark_dirty(context);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_queue(context, next, SULFUR_UI_FOCUS_GAINED,
                                     SULFUR_UI_SOURCE_KEYBOARD, 0U);
        }
    }
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_get_focus(const sulfur_ui_context *context,
                                  sulfur_ui_control **control)
{
    if (context == NULL || control == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *control = context->focused == NULL ? NULL : &context->focused->control;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_focus_next(sulfur_ui_context *context, bool reverse)
{
    if (context == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    size_t count = context->button_count;
    if (count == 0U) return SULFUR_STATUS_SUCCESS;
    size_t current = count;
    for (size_t i = 0U; i < count; ++i) {
        if (context->buttons[i] == context->focused) current = i;
    }
    for (size_t step = 0U; step < count; ++step) {
        size_t index = reverse
            ? (current == count ? count - 1U : (current + count - 1U - step) % count)
            : (current == count ? step : (current + 1U + step) % count);
        sulfur_ui_control *candidate = &context->buttons[index]->control;
        if (candidate->visible && candidate->enabled && candidate->focusable) {
            return sulfur_ui_focus_control(context, candidate, true);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status hover_at(sulfur_ui_context *context, double x, double y,
                               uint64_t timestamp, bool *over_control)
{
    sulfur_ui_control *hit = NULL;
    sulfur_status status = sulfur_ui_hit_test(context, x, y, &hit);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    *over_control = hit != NULL;
    for (size_t i = 0U; i < context->button_count; ++i) {
        sulfur_ui_button *button = context->buttons[i];
        bool hovered = &button->control == hit;
        if (button->hovered != hovered) {
            button->hovered = hovered;
            sulfur_ui_mark_dirty(context);
            status = sulfur_ui_queue(context, button, hovered
                ? SULFUR_UI_POINTER_ENTER : SULFUR_UI_POINTER_LEAVE,
                SULFUR_UI_SOURCE_POINTER, timestamp);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    if (context->capture != NULL &&
        context->capture_source == SULFUR_UI_SOURCE_POINTER) {
        sulfur_ui_button *button = context->capture;
        bool armed = false;
        status = sulfur_ui_hit_control(&button->control,
            x - button->control.bounds.x, y - button->control.bounds.y, &armed);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (button->armed != armed) {
            button->armed = armed;
            sulfur_ui_mark_dirty(context);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status pointer_event(sulfur_ui_context *context,
    const sulfur_input_event *event, uint32_t code, bool *handled)
{
    double x = context->pointer_x - context->config.origin_x;
    double y = context->pointer_y - context->config.origin_y;
    if (event->kind == SULFUR_INPUT_POINTER_LEFT) {
        context->pointer_known = false;
        bool over_control = false;
        sulfur_status status = hover_at(context, -1.0, -1.0, event->monotonic_ns, &over_control);
        if (status == SULFUR_STATUS_SUCCESS && context->capture != NULL &&
            context->capture_source == SULFUR_UI_SOURCE_POINTER) {
            status = sulfur_ui_cancel_button(context->capture, event->monotonic_ns);
        }
        return status;
    }
    if (event->kind == SULFUR_INPUT_POINTER_MOVED || event->kind == SULFUR_INPUT_POINTER_ENTERED) {
        context->pointer_x = event->x;
        context->pointer_y = event->y;
        context->pointer_known = true;
        x = event->x - context->config.origin_x;
        y = event->y - context->config.origin_y;
        bool over_control = false;
        sulfur_status status = hover_at(context, x, y, event->monotonic_ns,
                                        &over_control);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (context->capture != NULL && context->capture->slider != NULL &&
            context->capture_source == SULFUR_UI_SOURCE_POINTER) {
            status = sulfur_ui_slider_drag(context->capture->slider, x, y,
                event->device_id, 0U, event->monotonic_ns);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        *handled = context->capture != NULL || over_control;
        return SULFUR_STATUS_SUCCESS;
    }
    if (code != context->config.bindings.primary_button ||
        !context->pointer_known) return SULFUR_STATUS_SUCCESS;
    if (context->last_touch_ns != 0U && event->monotonic_ns != 0U &&
        event->monotonic_ns >= context->last_touch_ns &&
        event->monotonic_ns - context->last_touch_ns < 50000000U) {
        *handled = true;
        return SULFUR_STATUS_SUCCESS;
    }
    if (event->kind == SULFUR_INPUT_BUTTON_PRESSED) {
        if (context->capture != NULL) return SULFUR_STATUS_SUCCESS;
        sulfur_ui_control *hit = NULL;
        sulfur_status status = sulfur_ui_hit_test(context, x, y, &hit);
        if (status != SULFUR_STATUS_SUCCESS || hit == NULL) return status;
        sulfur_ui_button *button = hit->button;
        status = sulfur_ui_focus_control(context, hit, false);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        context->capture = button;
        context->capture_source = SULFUR_UI_SOURCE_POINTER;
        button->pressed = true;
        button->armed = true;
        button->repeated = false;
        sulfur_ui_mark_dirty(context);
        *handled = true;
        status = sulfur_ui_queue(context, button, SULFUR_UI_PRESSED,
            SULFUR_UI_SOURCE_POINTER, event->monotonic_ns);
        if (status == SULFUR_STATUS_SUCCESS && button->slider != NULL) {
            status = sulfur_ui_slider_begin(button->slider, x, y,
                SULFUR_UI_SOURCE_POINTER, event->device_id, 0U,
                event->monotonic_ns);
        } else if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_start_repeat(button);
        }
        return status;
    }
    if (event->kind == SULFUR_INPUT_BUTTON_RELEASED &&
        context->capture_source == SULFUR_UI_SOURCE_POINTER &&
        context->capture != NULL) {
        sulfur_ui_button *button = context->capture;
        if (button->slider != NULL) {
            if (button->slider->drag_device != event->device_id) {
                return SULFUR_STATUS_SUCCESS;
            }
            context->capture = NULL;
            button->pressed = false;
            button->armed = false;
            sulfur_ui_mark_dirty(context);
            *handled = true;
            sulfur_status status = sulfur_ui_slider_finish(button->slider, true,
                event->monotonic_ns);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            return sulfur_ui_queue(context, button, SULFUR_UI_RELEASED,
                SULFUR_UI_SOURCE_POINTER, event->monotonic_ns);
        }
        bool inside = false;
        sulfur_status status = sulfur_ui_hit_control(&button->control,
            x - button->control.bounds.x, y - button->control.bounds.y, &inside);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        bool complete = button->armed && inside;
        bool activate = complete && !button->repeated;
        context->capture = NULL;
        sulfur_ui_stop_repeat(button);
        button->pressed = false;
        button->armed = false;
        button->repeated = false;
        sulfur_ui_mark_dirty(context);
        *handled = true;
        status = sulfur_ui_queue(context, button, SULFUR_UI_RELEASED,
            SULFUR_UI_SOURCE_POINTER, event->monotonic_ns);
        if (status == SULFUR_STATUS_SUCCESS) {
            if (activate) {
                status = sulfur_ui_activate_internal(button,
                    SULFUR_UI_SOURCE_POINTER, event->monotonic_ns);
            } else if (!complete) {
                status = sulfur_ui_queue(context, button, SULFUR_UI_CANCELLED,
                    SULFUR_UI_SOURCE_POINTER, event->monotonic_ns);
            }
        }
        return status;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status touch_event(sulfur_ui_context *context,
    const sulfur_input_event *event, bool *handled)
{
    double x = event->x - context->config.origin_x;
    double y = event->y - context->config.origin_y;
    if (event->kind == SULFUR_INPUT_CONTACT_BEGAN) {
        if (context->capture != NULL) return SULFUR_STATUS_SUCCESS;
        sulfur_ui_control *hit = NULL;
        sulfur_status status = sulfur_ui_hit_test(context, x, y, &hit);
        if (status != SULFUR_STATUS_SUCCESS || hit == NULL) return status;
        context->capture = hit->button;
        context->capture_source = SULFUR_UI_SOURCE_TOUCH;
        context->capture_contact_id = event->contact_id;
        context->capture->pressed = true;
        context->capture->armed = true;
        context->capture->repeated = false;
        sulfur_ui_mark_dirty(context);
        *handled = true;
        status = sulfur_ui_queue(context, hit->button, SULFUR_UI_PRESSED,
            SULFUR_UI_SOURCE_TOUCH, event->monotonic_ns);
        if (status == SULFUR_STATUS_SUCCESS && hit->button->slider != NULL) {
            status = sulfur_ui_slider_begin(hit->button->slider, x, y,
                SULFUR_UI_SOURCE_TOUCH, event->device_id, event->contact_id,
                event->monotonic_ns);
        } else if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_start_repeat(hit->button);
        }
        return status;
    }
    if (context->capture == NULL ||
        context->capture_source != SULFUR_UI_SOURCE_TOUCH ||
        context->capture_contact_id != event->contact_id) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_ui_button *button = context->capture;
    *handled = true;
    if (button->slider != NULL) {
        if (button->slider->drag_device != event->device_id) {
            *handled = false;
            return SULFUR_STATUS_SUCCESS;
        }
        if (event->kind == SULFUR_INPUT_CONTACT_MOVED) {
            return sulfur_ui_slider_drag(button->slider, x, y,
                event->device_id, event->contact_id, event->monotonic_ns);
        }
        context->capture = NULL;
        context->last_touch_ns = event->monotonic_ns;
        button->pressed = false;
        button->armed = false;
        sulfur_ui_mark_dirty(context);
        sulfur_status status = sulfur_ui_slider_finish(button->slider,
            event->kind == SULFUR_INPUT_CONTACT_ENDED, event->monotonic_ns);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        return sulfur_ui_queue(context, button,
            event->kind == SULFUR_INPUT_CONTACT_ENDED
                ? SULFUR_UI_RELEASED : SULFUR_UI_CANCELLED,
            SULFUR_UI_SOURCE_TOUCH, event->monotonic_ns);
    }
    if (event->kind == SULFUR_INPUT_CONTACT_MOVED) {
        bool inside = false;
        sulfur_status status = sulfur_ui_hit_control(&button->control,
            x - button->control.bounds.x, y - button->control.bounds.y, &inside);
        if (status == SULFUR_STATUS_SUCCESS && button->armed != inside) {
            button->armed = inside;
            sulfur_ui_mark_dirty(context);
        }
        return status;
    }
    bool inside = false;
    sulfur_status status = sulfur_ui_hit_control(&button->control,
        x - button->control.bounds.x, y - button->control.bounds.y, &inside);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    bool complete = event->kind == SULFUR_INPUT_CONTACT_ENDED &&
                    button->armed && inside;
    bool activate = complete && !button->repeated;
    context->capture = NULL;
    sulfur_ui_stop_repeat(button);
    context->last_touch_ns = event->monotonic_ns;
    button->pressed = false;
    button->armed = false;
    button->repeated = false;
    sulfur_ui_mark_dirty(context);
    status = sulfur_ui_queue(context, button, SULFUR_UI_RELEASED,
        SULFUR_UI_SOURCE_TOUCH, event->monotonic_ns);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (activate) {
        return sulfur_ui_activate_internal(button, SULFUR_UI_SOURCE_TOUCH,
            event->monotonic_ns);
    }
    return complete ? SULFUR_STATUS_SUCCESS
        : sulfur_ui_queue(context, button, SULFUR_UI_CANCELLED,
            SULFUR_UI_SOURCE_TOUCH, event->monotonic_ns);
}

static sulfur_status key_event(sulfur_ui_context *context,
    const sulfur_input_event *event, uint32_t code, bool *handled)
{
    sulfur_ui_input_bindings *bindings = &context->config.bindings;
    bool press = event->kind == SULFUR_INPUT_KEY_PRESSED;
    bool release = event->kind == SULFUR_INPUT_KEY_RELEASED;
    if (code == bindings->shift_left || code == bindings->shift_right) {
        if (press || release) context->shift_down = press;
        return SULFUR_STATUS_SUCCESS;
    }
    if (code == bindings->tab && press) {
        *handled = true;
        return sulfur_ui_focus_next(context, context->shift_down);
    }
    if (code == bindings->escape && press) {
        if (context->capture != NULL) {
            *handled = true;
            return sulfur_ui_cancel_button(context->capture, event->monotonic_ns);
        }
        if (context->keyboard_active != NULL) {
            *handled = true;
            return sulfur_ui_cancel_button(context->keyboard_active,
                event->monotonic_ns);
        }
    }
    if ((press || event->kind == SULFUR_INPUT_KEY_REPEATED) &&
        context->focused != NULL && context->focused->slider != NULL) {
        sulfur_status status = sulfur_ui_slider_key(context->focused->slider,
            code, event->monotonic_ns, handled);
        if (status != SULFUR_STATUS_SUCCESS || *handled) return status;
    }
    if (code == bindings->space) {
        sulfur_ui_button *button = context->focused;
        if (button != NULL && button->slider != NULL) return SULFUR_STATUS_SUCCESS;
        if (press && button != NULL && context->keyboard_active == NULL) {
            context->keyboard_active = button;
            button->pressed = true;
            button->armed = true;
            button->repeated = false;
            sulfur_ui_mark_dirty(context);
            *handled = true;
            sulfur_status status = sulfur_ui_queue(context, button, SULFUR_UI_PRESSED,
                SULFUR_UI_SOURCE_KEYBOARD, event->monotonic_ns);
            if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_start_repeat(button);
            return status;
        }
        if (release && context->keyboard_active != NULL) {
            button = context->keyboard_active;
            context->keyboard_active = NULL;
            sulfur_ui_stop_repeat(button);
            button->pressed = false;
            button->armed = false;
            bool repeated = button->repeated;
            button->repeated = false;
            sulfur_ui_mark_dirty(context);
            *handled = true;
            sulfur_status status = sulfur_ui_queue(context, button,
                SULFUR_UI_RELEASED, SULFUR_UI_SOURCE_KEYBOARD,
                event->monotonic_ns);
            return status == SULFUR_STATUS_SUCCESS && !repeated
                ? sulfur_ui_activate_internal(button, SULFUR_UI_SOURCE_KEYBOARD,
                    event->monotonic_ns) : status;
        }
    }
    if (code == bindings->enter && press) {
        sulfur_ui_button *button = context->focused;
        if (button != NULL && (button->checkbox != NULL ||
                               button->slider != NULL)) button = NULL;
        if (button == NULL) {
            for (size_t i = 0U; i < context->button_count; ++i) {
                if (context->buttons[i]->default_action &&
                    context->buttons[i]->control.enabled &&
                    context->buttons[i]->control.visible) {
                    button = context->buttons[i];
                    break;
                }
            }
        }
        if (button != NULL) {
            *handled = true;
            return sulfur_ui_activate_internal(button, SULFUR_UI_SOURCE_KEYBOARD,
                event->monotonic_ns);
        }
    }
    if (event->kind == SULFUR_INPUT_KEY_REPEATED &&
        (code == bindings->tab || code == bindings->space ||
         code == bindings->enter)) {
        *handled = context->focused != NULL;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_handle_input(sulfur_ui_context *context,
    const sulfur_input_event *event, bool *handled)
{
    if (context == NULL || event == NULL || handled == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *handled = false;
    if (context->config.window_id != 0U &&
        event->window_id != context->config.window_id &&
        event->kind != SULFUR_INPUT_EVENTS_LOST && event->kind != SULFUR_INPUT_DEVICE_DISCONNECTED) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (event->kind == SULFUR_INPUT_MODIFIERS_CHANGED) {
        context->shift_down = (event->modifiers & SULFUR_INPUT_MOD_SHIFT) != 0U;
    } else if (event->kind == SULFUR_INPUT_FOCUS_CHANGED && !event->focused) {
        if (context->capture != NULL) {
            status = sulfur_ui_cancel_button(context->capture, event->monotonic_ns);
        }
        if (status == SULFUR_STATUS_SUCCESS && context->keyboard_active != NULL) {
            status = sulfur_ui_cancel_button(context->keyboard_active,
                event->monotonic_ns);
        }
        if (status == SULFUR_STATUS_SUCCESS && context->focused != NULL) {
            status = sulfur_ui_focus_control(context, NULL, false);
        }
        context->shift_down = false;
    } else if (event->kind == SULFUR_INPUT_EVENTS_LOST ||
               event->kind == SULFUR_INPUT_DEVICE_DISCONNECTED) {
        if (context->capture != NULL) {
            status = sulfur_ui_cancel_button(context->capture, event->monotonic_ns);
        }
        if (status == SULFUR_STATUS_SUCCESS && context->keyboard_active != NULL) {
            status = sulfur_ui_cancel_button(context->keyboard_active,
                event->monotonic_ns);
        }
    } else {
        uint32_t code = (uint32_t)event->control_index;
        if (context->config.input != NULL &&
            (event->kind == SULFUR_INPUT_BUTTON_PRESSED ||
             event->kind == SULFUR_INPUT_BUTTON_RELEASED ||
             event->kind == SULFUR_INPUT_KEY_PRESSED ||
             event->kind == SULFUR_INPUT_KEY_RELEASED ||
             event->kind == SULFUR_INPUT_KEY_REPEATED)) {
            sulfur_input_control input_control = {0};
            status = sulfur_input_control_get(context->config.input,
                event->device_id, event->control_index, &input_control);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            code = input_control.meaning != 0U
                ? input_control.meaning : input_control.native_code;
        }
        if (event->kind == SULFUR_INPUT_SCROLLED && event->control_index == 0U && context->pointer_known) {
            sulfur_ui_control *hit = NULL;
            status = sulfur_ui_hit_test(context,
                context->pointer_x - context->config.origin_x,
                context->pointer_y - context->config.origin_y, &hit);
            if (status == SULFUR_STATUS_SUCCESS && hit != NULL &&
                hit->button->slider != NULL) {
                status = sulfur_ui_slider_wheel(hit->button->slider,
                    event->value, event->monotonic_ns, handled);
            }
        } else if (event->kind == SULFUR_INPUT_POINTER_MOVED ||
            event->kind == SULFUR_INPUT_POINTER_ENTERED ||
            event->kind == SULFUR_INPUT_POINTER_LEFT ||
            event->kind == SULFUR_INPUT_BUTTON_PRESSED ||
            event->kind == SULFUR_INPUT_BUTTON_RELEASED) {
            bool controller = false;
            if (context->config.input != NULL &&
                (event->kind == SULFUR_INPUT_BUTTON_PRESSED ||
                 event->kind == SULFUR_INPUT_BUTTON_RELEASED)) {
                sulfur_input_device_info info = {0};
                status = sulfur_input_device_get(context->config.input,
                    event->device_id, &info);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                controller = info.classification == SULFUR_INPUT_CLASS_CONTROLLER;
            }
            if (controller) {
                sulfur_ui_slider *slider = context->focused == NULL
                    ? NULL : context->focused->slider;
                int direction = 0;
                bool page = false;
                if (slider != NULL && event->kind == SULFUR_INPUT_BUTTON_PRESSED &&
                    code != 0U) {
                    if (code == context->config.bindings.slider_increase) {
                        direction = 1;
                    } else if (code == context->config.bindings.slider_decrease) {
                        direction = -1;
                    } else if (code == context->config.bindings.slider_page_increase) {
                        direction = 1;
                        page = true;
                    } else if (code == context->config.bindings.slider_page_decrease) {
                        direction = -1;
                        page = true;
                    }
                }
                if (direction != 0) {
                    *handled = true;
                    status = sulfur_ui_slider_adjust(slider, direction, page,
                        SULFUR_UI_SOURCE_CONTROLLER, event->monotonic_ns);
                } else if (event->kind == SULFUR_INPUT_BUTTON_PRESSED &&
                    code == context->config.bindings.controller_activate &&
                    code != 0U && context->focused != NULL &&
                    context->focused->slider == NULL) {
                    *handled = true;
                    status = sulfur_ui_activate_internal(context->focused,
                        SULFUR_UI_SOURCE_CONTROLLER, event->monotonic_ns);
                } else if (event->kind == SULFUR_INPUT_BUTTON_PRESSED &&
                    code == context->config.bindings.controller_next && code != 0U) {
                    *handled = true;
                    status = sulfur_ui_focus_next(context, false);
                } else if (event->kind == SULFUR_INPUT_BUTTON_PRESSED &&
                    code == context->config.bindings.controller_previous && code != 0U) {
                    *handled = true;
                    status = sulfur_ui_focus_next(context, true);
                }
            } else {
                status = pointer_event(context, event, code, handled);
            }
        } else if (event->kind >= SULFUR_INPUT_CONTACT_BEGAN &&
                   event->kind <= SULFUR_INPUT_CONTACT_CANCELLED) {
            status = touch_event(context, event, handled);
        } else if (event->kind == SULFUR_INPUT_KEY_PRESSED ||
                   event->kind == SULFUR_INPUT_KEY_RELEASED ||
                   event->kind == SULFUR_INPUT_KEY_REPEATED) {
            status = key_event(context, event, code, handled);
        }
    }
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_render(sulfur_ui_context *context,
                                sulfur_graphics_target *target, double scale)
{
    if (context == NULL || target == NULL || context->config.graphics == NULL ||
        !isfinite(scale) || scale <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    context->render_scale = scale;
    sulfur_mat4f previous = {0};
    sulfur_status status = sulfur_graphics_get_mapping(target, &previous);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = sulfur_graphics_set_mapping(target,
        sulfur_transform_scale_uniform_f32(1.0f));
    for (size_t i = 0U; status == SULFUR_STATUS_SUCCESS &&
         i < context->button_count; ++i) {
        if (context->buttons[i]->control.visible) {
            status = context->buttons[i]->slider != NULL
                ? sulfur_ui_slider_render(context->buttons[i]->slider,
                    target, scale)
                : context->buttons[i]->checkbox == NULL
                    ? sulfur_ui_button_render(context->buttons[i], target, scale)
                    : sulfur_ui_checkbox_render(context->buttons[i]->checkbox,
                        target, scale);
        }
    }
    sulfur_status restore = sulfur_graphics_set_mapping(target, previous);
    if (status == SULFUR_STATUS_SUCCESS) status = restore;
    if (status == SULFUR_STATUS_SUCCESS) context->dirty = false;
    return status;
}
