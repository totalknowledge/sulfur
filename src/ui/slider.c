#include "ui/ui_internal.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>

const sulfur_event_type sulfur_ui_slider_event_type = {
    .size = sizeof(sulfur_ui_slider_event),
};

static bool valid_range(double minimum, double maximum, double step)
{
    double span = maximum - minimum;
    if (!isfinite(minimum) || !isfinite(maximum) || !isfinite(span) ||
        span <= 0.0 || !isfinite(step) || step < 0.0) {
        return false;
    }
    if (step > 0.0 &&
        ((long double)span / (long double)step > 4503599627370496.0L ||
         (step <= span && minimum + step == minimum))) {
        return false;
    }
    return true;
}

static double normalized_value(const sulfur_ui_slider *slider, double value)
{
    if (value <= slider->minimum) {
        return slider->minimum;
    }
    if (value >= slider->maximum) {
        return slider->maximum;
    }
    if (slider->step == 0.0) {
        return value;
    }
    long double index = floorl(((long double)value - slider->minimum) /
                               slider->step);
    long double lower = (long double)slider->minimum + index * slider->step;
    long double upper = lower + slider->step;
    if (upper > slider->maximum) {
        upper = slider->maximum;
    }
    return (double)((long double)value - lower < upper - (long double)value
        ? lower : upper);
}

static sulfur_status slider_event(sulfur_ui_slider *slider,
    sulfur_ui_slider_event_kind kind, double previous, double value,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_context *context = slider->button->control.context;
    sulfur_ui_slider_event event = {
        .context_id = context->config.context_id,
        .control_id = slider->button->control.id,
        .kind = kind,
        .previous = previous,
        .value = value,
        .source = source,
        .monotonic_ns = timestamp,
    };
    return sulfur_event_enqueue(context->config.events,
        &sulfur_ui_slider_event_type, &event);
}

static void slider_dirty(sulfur_ui_slider *slider)
{
    sulfur_ui_context *context = slider->button->control.context;
    sulfur_ui_mark_dirty(context);
    sulfur_ui_notify_dirty(context);
}

static double slider_display(const sulfur_ui_slider *slider)
{
    return slider->dragging ? slider->preview : slider->value;
}

static sulfur_status slider_change(sulfur_ui_slider *slider, double value,
    sulfur_ui_activation_source source, uint64_t timestamp, bool preview_only,
    bool notify)
{
    double next = normalized_value(slider, value);
    double previous = preview_only ? slider->preview : slider->value;
    if (next == previous) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (preview_only) {
        slider->preview = next;
    } else {
        slider->value = next;
        slider->preview = next;
    }
    slider_dirty(slider);
    return notify ? slider_event(slider, preview_only
        ? SULFUR_UI_SLIDER_PREVIEW_CHANGED : SULFUR_UI_SLIDER_VALUE_CHANGED,
        previous, next, source, timestamp) : SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_create(sulfur_ui_context *context,
                                       sulfur_ui_slider **slider)
{
    if (context == NULL || slider == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *slider = NULL;
    sulfur_ui_slider *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_ui_button *button = NULL;
    sulfur_status status = sulfur_ui_button_create(context, &button);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    created->button = button;
    created->maximum = 100.0;
    created->track_thickness = 6.0;
    created->handle_width = 18.0;
    created->handle_height = 18.0;
    button->slider = created;
    button->control.bounds = (sulfur_ui_rect){0.0, 0.0, 160.0, 32.0};
    *slider = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_slider_destroy(sulfur_ui_slider *slider)
{
    if (slider != NULL) {
        sulfur_ui_button_destroy(slider->button);
    }
}

void sulfur_ui_slider_release(sulfur_ui_slider *slider)
{
    free(slider);
}

sulfur_ui_control *sulfur_ui_slider_control(sulfur_ui_slider *slider)
{
    return slider == NULL ? NULL : &slider->button->control;
}

sulfur_status sulfur_ui_slider_get_value(const sulfur_ui_slider *slider,
                                         double *value)
{
    if (slider == NULL || value == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *value = slider->value;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_get_preview(const sulfur_ui_slider *slider,
                                           double *value)
{
    if (slider == NULL || value == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *value = slider_display(slider);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_value(sulfur_ui_slider *slider,
                                         double value, bool notify)
{
    if (slider == NULL || !isfinite(value)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (slider->dragging) {
        sulfur_status status = sulfur_ui_cancel_button(slider->button, 0U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return slider_change(slider, value, SULFUR_UI_SOURCE_PROGRAMMATIC,
        0U, false, notify);
}

sulfur_status sulfur_ui_slider_get_range(const sulfur_ui_slider *slider,
                                         double *minimum, double *maximum)
{
    if (slider == NULL || minimum == NULL || maximum == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *minimum = slider->minimum;
    *maximum = slider->maximum;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_range(sulfur_ui_slider *slider,
                                         double minimum, double maximum)
{
    if (slider == NULL || !valid_range(minimum, maximum, slider->step)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (slider->dragging) {
        sulfur_status status = sulfur_ui_cancel_button(slider->button, 0U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    slider->minimum = minimum;
    slider->maximum = maximum;
    slider->value = normalized_value(slider, slider->value);
    slider->preview = slider->value;
    slider_dirty(slider);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_get_step(const sulfur_ui_slider *slider,
                                        double *step)
{
    if (slider == NULL || step == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *step = slider->step;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_step(sulfur_ui_slider *slider, double step)
{
    if (slider == NULL || !valid_range(slider->minimum, slider->maximum, step)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (slider->dragging) {
        sulfur_status status = sulfur_ui_cancel_button(slider->button, 0U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    slider->step = step;
    slider->value = normalized_value(slider, slider->value);
    slider->preview = slider->value;
    slider_dirty(slider);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_orientation(sulfur_ui_slider *slider,
    sulfur_ui_slider_orientation orientation)
{
    if (slider == NULL || (orientation != SULFUR_UI_SLIDER_HORIZONTAL &&
                           orientation != SULFUR_UI_SLIDER_VERTICAL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (slider->dragging) {
        sulfur_status status = sulfur_ui_cancel_button(slider->button, 0U);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    slider->orientation = orientation;
    slider_dirty(slider);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_reversed(sulfur_ui_slider *slider,
                                            bool reversed)
{
    if (slider == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (slider->dragging) {
        sulfur_status status = sulfur_ui_cancel_button(slider->button, 0U);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    slider->reversed = reversed;
    slider_dirty(slider);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_keyboard_increment(sulfur_ui_slider *slider,
                                                       double increment)
{
    if (slider == NULL || !isfinite(increment) || increment < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    slider->keyboard_increment = increment;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_page_increment(sulfur_ui_slider *slider,
                                                   double increment)
{
    if (slider == NULL || !isfinite(increment) || increment < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    slider->page_increment = increment;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_wheel_increment(sulfur_ui_slider *slider,
                                                    double increment)
{
    if (slider == NULL || !isfinite(increment) || increment < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    slider->wheel_increment = increment;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_update_mode(sulfur_ui_slider *slider,
    sulfur_ui_slider_update_mode mode)
{
    if (slider == NULL || (mode != SULFUR_UI_SLIDER_LIVE &&
                           mode != SULFUR_UI_SLIDER_COMMIT_ON_RELEASE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (slider->dragging) {
        sulfur_status status = sulfur_ui_cancel_button(slider->button, 0U);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    slider->update_mode = mode;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_track_click(sulfur_ui_slider *slider,
    sulfur_ui_slider_track_click behavior)
{
    if (slider == NULL || (behavior != SULFUR_UI_SLIDER_TRACK_JUMP &&
                           behavior != SULFUR_UI_SLIDER_TRACK_PAGE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    slider->track_click = behavior;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_style(sulfur_ui_slider *slider,
                                         const sulfur_ui_style *style)
{
    if (slider == NULL || style == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    slider->button->style = *style;
    slider_dirty(slider);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_geometry(sulfur_ui_slider *slider,
    double track_thickness, double handle_width, double handle_height)
{
    if (slider == NULL || !isfinite(track_thickness) ||
        !isfinite(handle_width) || !isfinite(handle_height) ||
        track_thickness <= 0.0 || handle_width <= 0.0 ||
        handle_height <= 0.0 || track_thickness > FLT_MAX * 0.5 ||
        handle_width > FLT_MAX * 0.5 ||
        handle_height > FLT_MAX * 0.5) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (slider->dragging) {
        sulfur_status status = sulfur_ui_cancel_button(slider->button, 0U);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    slider->track_thickness = track_thickness;
    slider->handle_width = handle_width;
    slider->handle_height = handle_height;
    slider_dirty(slider);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_measure(const sulfur_ui_slider *slider,
                                       double *width, double *height)
{
    if (slider == NULL || width == NULL || height == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *width = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL ? 160.0 : 32.0;
    *height = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL ? 32.0 : 160.0;
    return SULFUR_STATUS_SUCCESS;
}

static void slider_axis(const sulfur_ui_slider *slider, double *start,
                        double *travel)
{
    const sulfur_ui_control *control = &slider->button->control;
    double origin = 0.0;
    double extent = 0.0;
    double leading = 0.0;
    double trailing = 0.0;
    double handle_extent = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL
        ? slider->handle_width : slider->handle_height;
    if (slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL) {
        origin = control->bounds.x;
        extent = control->bounds.width;
        leading = control->padding.left;
        trailing = control->padding.right;
    } else {
        origin = control->bounds.y;
        extent = control->bounds.height;
        leading = control->padding.top;
        trailing = control->padding.bottom;
    }
    if (extent < handle_extent) {
        *start = origin + extent * 0.5;
        *travel = 0.0;
        return;
    }
    double low = origin + handle_extent * 0.5;
    double high = origin + extent - handle_extent * 0.5;
    *start = fmax(low, fmin(high, low + leading));
    double end = fmax(*start, fmin(high, high - trailing));
    *travel = end - *start;
}

static double slider_fraction(const sulfur_ui_slider *slider, double value)
{
    double fraction = (value - slider->minimum) /
                      (slider->maximum - slider->minimum);
    if (slider->orientation == SULFUR_UI_SLIDER_VERTICAL) {
        fraction = 1.0 - fraction;
    }
    return slider->reversed ? 1.0 - fraction : fraction;
}

static double slider_from_coordinate(const sulfur_ui_slider *slider,
                                      double coordinate)
{
    double start = 0.0;
    double travel = 0.0;
    slider_axis(slider, &start, &travel);
    if (travel == 0.0) {
        return slider_display(slider);
    }
    double fraction = (coordinate - slider->drag_offset - start) / travel;
    fraction = fmax(0.0, fmin(1.0, fraction));
    if (slider->reversed) {
        fraction = 1.0 - fraction;
    }
    if (slider->orientation == SULFUR_UI_SLIDER_VERTICAL) {
        fraction = 1.0 - fraction;
    }
    return slider->minimum + fraction * (slider->maximum - slider->minimum);
}

sulfur_status sulfur_ui_slider_begin(sulfur_ui_slider *slider, double x,
    double y, sulfur_ui_activation_source source, sulfur_input_device_id device,
    uint64_t contact, uint64_t timestamp)
{
    if (slider == NULL || !isfinite(x) || !isfinite(y)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double coordinate = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL ? x : y;
    double handle_along = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL
        ? slider->handle_width : slider->handle_height;
    double handle_across = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL
        ? slider->handle_height : slider->handle_width;
    double start = 0.0;
    double travel = 0.0;
    slider_axis(slider, &start, &travel);
    double center = start + slider_fraction(slider, slider->value) * travel;
    double perpendicular = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL
        ? y - (slider->button->control.bounds.y +
               slider->button->control.bounds.height * 0.5)
        : x - (slider->button->control.bounds.x +
               slider->button->control.bounds.width * 0.5);
    bool on_handle = fabs(coordinate - center) <= handle_along * 0.5 &&
                     fabs(perpendicular) <= handle_across * 0.5;
    slider->dragging = true;
    slider->drag_source = source;
    slider->drag_device = device;
    slider->drag_contact = contact;
    slider->preview = slider->value;
    slider->drag_offset = on_handle ? coordinate - center : 0.0;
    sulfur_status status = slider_event(slider, SULFUR_UI_SLIDER_DRAG_STARTED,
        slider->value, slider->value, source, timestamp);
    if (status != SULFUR_STATUS_SUCCESS || on_handle) {
        return status;
    }
    if (slider->track_click == SULFUR_UI_SLIDER_TRACK_PAGE) {
        double increment = slider->page_increment > 0.0
            ? slider->page_increment : (slider->maximum - slider->minimum) * 0.1;
        double direction = coordinate > center ? 1.0 : -1.0;
        if (slider_fraction(slider, slider->maximum) == 0.0) {
            direction = -direction;
        }
        double next = slider->value + direction * increment;
        if (!isfinite(next)) {
            next = direction > 0.0 ? slider->maximum : slider->minimum;
        }
        status = slider_change(slider, next, source, timestamp,
            slider->update_mode == SULFUR_UI_SLIDER_COMMIT_ON_RELEASE, true);
        slider->drag_offset = coordinate -
            (start + slider_fraction(slider, slider_display(slider)) * travel);
        return status;
    }
    return sulfur_ui_slider_drag(slider, x, y, device, contact, timestamp);
}

sulfur_status sulfur_ui_slider_drag(sulfur_ui_slider *slider, double x,
    double y, sulfur_input_device_id device, uint64_t contact,
    uint64_t timestamp)
{
    if (slider == NULL || !isfinite(x) || !isfinite(y)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!slider->dragging || slider->drag_device != device ||
        slider->drag_contact != contact) {
        return SULFUR_STATUS_SUCCESS;
    }
    double coordinate = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL ? x : y;
    return slider_change(slider, slider_from_coordinate(slider, coordinate),
        slider->drag_source, timestamp,
        slider->update_mode == SULFUR_UI_SLIDER_COMMIT_ON_RELEASE, true);
}

sulfur_status sulfur_ui_slider_finish(sulfur_ui_slider *slider, bool complete,
    uint64_t timestamp)
{
    if (slider == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!slider->dragging) {
        return SULFUR_STATUS_SUCCESS;
    }
    slider->dragging = false;
    sulfur_ui_activation_source source = slider->drag_source;
    if (!complete) {
        slider->preview = slider->value;
        slider_dirty(slider);
        return slider_event(slider, SULFUR_UI_SLIDER_DRAG_CANCELLED,
            slider->value, slider->value, source, timestamp);
    }
    double previous = slider->value;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (slider->update_mode == SULFUR_UI_SLIDER_COMMIT_ON_RELEASE) {
        status = slider_change(slider, slider->preview, source, timestamp,
            false, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = slider_event(slider, SULFUR_UI_SLIDER_DRAG_COMPLETED,
            previous, slider->value, source, timestamp);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = slider_event(slider, SULFUR_UI_SLIDER_VALUE_COMMITTED,
            previous, slider->value, source, timestamp);
    }
    return status;
}

static double slider_next_step(const sulfur_ui_slider *slider, bool increase)
{
    double current = slider->value;
    if (increase && current >= slider->maximum) {
        return current;
    }
    if (!increase && current <= slider->minimum) {
        return current;
    }
    long double index = floorl(((long double)current - slider->minimum) /
                               slider->step);
    long double stepped = (long double)slider->minimum + index * slider->step;
    if (increase) {
        stepped += slider->step;
    } else if (current <= (double)stepped) {
        stepped -= slider->step;
    }
    return (double)fmaxl(slider->minimum, fminl(slider->maximum, stepped));
}

sulfur_status sulfur_ui_slider_adjust(sulfur_ui_slider *slider, int direction,
    bool page, sulfur_ui_activation_source source, uint64_t timestamp)
{
    if (slider == NULL || (direction != -1 && direction != 1)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double next = 0.0;
    if (!page && slider->step > 0.0) {
        next = slider_next_step(slider, direction > 0);
    } else {
        double increment = page ? slider->page_increment
                                : slider->keyboard_increment;
        if (increment == 0.0) {
            increment = (slider->maximum - slider->minimum) *
                        (page ? 0.1 : 0.01);
        }
        next = slider->value + direction * increment;
        if (!isfinite(next)) {
            next = direction > 0 ? slider->maximum : slider->minimum;
        }
    }
    return slider_change(slider, next, source, timestamp, false, true);
}

sulfur_status sulfur_ui_slider_wheel(sulfur_ui_slider *slider, double delta,
    uint64_t timestamp, bool *handled)
{
    if (slider == NULL || handled == NULL || !isfinite(delta)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (slider->wheel_increment == 0.0 || delta == 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    *handled = true;
    double next = slider->value + delta * slider->wheel_increment;
    if (!isfinite(next)) {
        next = delta > 0.0 ? slider->maximum : slider->minimum;
    }
    return slider_change(slider, next, SULFUR_UI_SOURCE_POINTER,
        timestamp, false, true);
}

sulfur_status sulfur_ui_slider_key(sulfur_ui_slider *slider, uint32_t code,
    uint64_t timestamp, bool *handled)
{
    if (slider == NULL || handled == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_input_bindings *bindings =
        &slider->button->control.context->config.bindings;
    int direction = 0;
    bool page = false;
    if (code == bindings->home) {
        *handled = true;
        return slider_change(slider, slider->minimum, SULFUR_UI_SOURCE_KEYBOARD,
            timestamp, false, true);
    }
    if (code == bindings->end) {
        *handled = true;
        return slider_change(slider, slider->maximum, SULFUR_UI_SOURCE_KEYBOARD,
            timestamp, false, true);
    }
    if (code == bindings->page_up || code == bindings->page_down) {
        direction = code == bindings->page_up ? 1 : -1;
        page = true;
    } else if (slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL &&
               (code == bindings->left || code == bindings->right)) {
        direction = code == bindings->right ? 1 : -1;
        if (slider->reversed) {
            direction = -direction;
        }
    } else if (slider->orientation == SULFUR_UI_SLIDER_VERTICAL &&
               (code == bindings->up || code == bindings->down)) {
        direction = code == bindings->up ? 1 : -1;
        if (slider->reversed) {
            direction = -direction;
        }
    }
    if (direction == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    *handled = true;
    return sulfur_ui_slider_adjust(slider, direction, page,
        SULFUR_UI_SOURCE_KEYBOARD, timestamp);
}

sulfur_status sulfur_ui_slider_render(sulfur_ui_slider *slider,
    sulfur_graphics_target *target, double scale)
{
    (void)scale;
    sulfur_ui_button *button = slider->button;
    sulfur_ui_rect bounds = button->control.bounds;
    if (bounds.width <= 0.0 || bounds.height <= 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (fabs(bounds.x) > FLT_MAX * 0.25 ||
        fabs(bounds.y) > FLT_MAX * 0.25 ||
        bounds.width > FLT_MAX * 0.25 ||
        bounds.height > FLT_MAX * 0.25) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_ui_button_state state = {0};
    sulfur_status status = sulfur_ui_button_get_state(button, &state);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_ui_style_values values = {0};
    sulfur_ui_style_resolve(button->control.context->theme,
        &button->style, &state, &values);
    sulfur_graphics_color track = values.border;
    sulfur_graphics_color fill = values.focus;
    sulfur_graphics_color handle = values.background;
    track.alpha *= (float)values.opacity;
    fill.alpha *= (float)values.opacity;
    handle.alpha *= (float)values.opacity;
    double start = 0.0;
    double travel = 0.0;
    slider_axis(slider, &start, &travel);
    double fraction = slider_fraction(slider, slider_display(slider));
    double center = start + fraction * travel;
    double handle_along = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL
        ? slider->handle_width : slider->handle_height;
    double half_along = handle_along * 0.5;
    double thickness = slider->track_thickness;
    double direction = slider_fraction(slider, slider->maximum) >
        slider_fraction(slider, slider->minimum) ? 1.0 : -1.0;
    double fill_start = start + slider_fraction(slider, slider->minimum) *
        travel - direction * half_along;
    double fill_end = center +
        (slider_display(slider) == slider->maximum ? direction * half_along : 0.0);
    bool has_fill = slider_display(slider) > slider->minimum;
    if (slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL) {
        double y = bounds.y + bounds.height * 0.5;
        status = sulfur_graphics_fill_rounded_rect(target,
            (float)(start - half_along), (float)(y - thickness * 0.5),
            (float)(travel + handle_along), (float)thickness,
            (float)(thickness * 0.5), track);
        double fill_width = fabs(fill_end - fill_start);
        if (status == SULFUR_STATUS_SUCCESS && has_fill && fill_width > 0.0) {
            status = sulfur_graphics_fill_rounded_rect(target,
                (float)fmin(fill_end, fill_start),
                (float)(y - thickness * 0.5),
                (float)fill_width, (float)thickness,
                (float)(thickness * 0.5), fill);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_fill_rounded_rect(target,
                (float)(center - half_along),
                (float)(y - slider->handle_height * 0.5),
                (float)slider->handle_width, (float)slider->handle_height,
                (float)(fmin(slider->handle_width,
                    slider->handle_height) * 0.5), handle);
        }
    } else {
        double x = bounds.x + bounds.width * 0.5;
        status = sulfur_graphics_fill_rounded_rect(target,
            (float)(x - thickness * 0.5), (float)(start - half_along),
            (float)thickness, (float)(travel + handle_along),
            (float)(thickness * 0.5), track);
        double fill_height = fabs(fill_end - fill_start);
        if (status == SULFUR_STATUS_SUCCESS && has_fill && fill_height > 0.0) {
            status = sulfur_graphics_fill_rounded_rect(target,
                (float)(x - thickness * 0.5),
                (float)fmin(fill_end, fill_start),
                (float)thickness, (float)fill_height,
                (float)(thickness * 0.5), fill);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_graphics_fill_rounded_rect(target,
                (float)(x - slider->handle_width * 0.5),
                (float)(center - half_along),
                (float)slider->handle_width, (float)slider->handle_height,
                (float)(fmin(slider->handle_width,
                    slider->handle_height) * 0.5), handle);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && state.focus_visible) {
        status = sulfur_graphics_stroke_rect(target,
            (float)(bounds.x - 2.0), (float)(bounds.y - 2.0),
            (float)(bounds.width + 4.0), (float)(bounds.height + 4.0),
            2.0f, values.focus);
    }
    return status;
}
