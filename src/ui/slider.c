#include "ui/ui_internal.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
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
    sulfur_ui_context *context = slider->control.context;
    sulfur_ui_slider_event event = {
        .context_id = context->config.context_id,
        .control_id = slider->control.id,
        .kind = kind,
        .previous = previous,
        .value = value,
        .source = source,
        .monotonic_ns = timestamp,
    };
    return sulfur_event_enqueue(context->config.events,
        &sulfur_ui_slider_event_type, &event);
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
    sulfur_status status = notify ? slider_event(slider, preview_only
        ? SULFUR_UI_SLIDER_PREVIEW_CHANGED : SULFUR_UI_SLIDER_VALUE_CHANGED,
        previous, next, source, timestamp) : SULFUR_STATUS_SUCCESS;
    sulfur_ui_control_invalidate(&slider->control);
    return status;
}

static const sulfur_ui_control_ops slider_ops;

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
    sulfur_status status = sulfur_ui_control_register(context, &created->control,
        &slider_ops, SULFUR_UI_ROLE_SLIDER, (sulfur_ui_rect){0.0, 0.0, 160.0, 32.0});
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    created->control.style = &created->style;
    sulfur_ui_style_init(&created->style, SULFUR_UI_STYLE_STANDARD);
    created->maximum = 100.0;
    created->track_thickness = 6.0;
    created->handle_width = 18.0;
    created->handle_height = 18.0;
    *slider = created;
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_slider_destroy(sulfur_ui_slider *slider)
{
    if (slider != NULL) {
        sulfur_ui_control_destroy(&slider->control);
    }
}

static void slider_destroy(sulfur_ui_control *control)
{
    sulfur_ui_slider *slider = (sulfur_ui_slider *)control;
    for (size_t layer = 0U; layer < SULFUR_UI_SLIDER_LAYER_COUNT; ++layer) {
        for (size_t state = 0U; state < SULFUR_UI_VISUAL_STATE_COUNT; ++state) {
            sulfur_ui_skin_release(&slider->skins[layer][state]);
        }
    }
}

static void slider_release_graphics(sulfur_ui_control *control)
{
    sulfur_ui_slider *slider = (sulfur_ui_slider *)control;
    for (size_t layer = 0U; layer < SULFUR_UI_SLIDER_LAYER_COUNT; ++layer) {
        for (size_t state = 0U; state < SULFUR_UI_VISUAL_STATE_COUNT; ++state) {
            sulfur_ui_skin_release_texture(&slider->skins[layer][state]);
        }
    }
}

static sulfur_status slider_replace_skin(sulfur_ui_slider *slider, sulfur_ui_slider_layer layer,
    sulfur_ui_visual_state state, const sulfur_svg *document, sulfur_svg *owned,
    const char *element_id, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    if (slider == NULL || layer < SULFUR_UI_SLIDER_BACKGROUND ||
        layer >= SULFUR_UI_SLIDER_LAYER_COUNT || state < SULFUR_UI_VISUAL_NORMAL ||
        state >= SULFUR_UI_VISUAL_STATE_COUNT) {
        sulfur_svg_destroy(owned);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_skin_replace(slider->control.context, &slider->skins[layer][state],
                                   document, owned, element_id, sizing, nine_slice);
}

sulfur_status sulfur_ui_slider_set_skin_svg(sulfur_ui_slider *slider,
    sulfur_ui_slider_layer layer, sulfur_ui_visual_state state, const sulfur_svg *document,
    const char *element_id, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    return slider_replace_skin(slider, layer, state, document, NULL, element_id, sizing, nine_slice);
}

sulfur_status sulfur_ui_slider_set_skin_memory(sulfur_ui_slider *slider,
    sulfur_ui_slider_layer layer, sulfur_ui_visual_state state, const void *data, size_t byte_count,
    const char *element_id, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_memory(data, byte_count, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? slider_replace_skin(slider, layer, state, document, document, element_id, sizing, nine_slice)
        : status;
}

sulfur_status sulfur_ui_slider_set_skin_file(sulfur_ui_slider *slider,
    sulfur_ui_slider_layer layer, sulfur_ui_visual_state state, const char *path,
    const char *element_id, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_file(path, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? slider_replace_skin(slider, layer, state, document, document, element_id, sizing, nine_slice)
        : status;
}

sulfur_status sulfur_ui_slider_set_ticks(sulfur_ui_slider *slider, uint32_t count, bool labels)
{
    if (slider == NULL || count == 1U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count > 1024U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (slider->tick_count != count || slider->show_tick_labels != labels) {
        slider->tick_count = count;
        slider->show_tick_labels = labels;
        sulfur_ui_control_invalidate(&slider->control);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_value_display(sulfur_ui_slider *slider, bool visible)
{
    if (slider == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (slider->show_value != visible) {
        slider->show_value = visible;
        sulfur_ui_control_invalidate(&slider->control);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_ui_control *sulfur_ui_slider_control(sulfur_ui_slider *slider)
{
    return slider == NULL ? NULL : &slider->control;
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
        sulfur_status status = sulfur_ui_control_cancel(&slider->control, 0U);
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
        sulfur_status status = sulfur_ui_control_cancel(&slider->control, 0U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    slider->minimum = minimum;
    slider->maximum = maximum;
    slider->value = normalized_value(slider, slider->value);
    slider->preview = slider->value;
    sulfur_ui_control_invalidate(&slider->control);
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
        sulfur_status status = sulfur_ui_control_cancel(&slider->control, 0U);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    slider->step = step;
    slider->value = normalized_value(slider, slider->value);
    slider->preview = slider->value;
    sulfur_ui_control_invalidate(&slider->control);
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
        sulfur_status status = sulfur_ui_control_cancel(&slider->control, 0U);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    slider->orientation = orientation;
    sulfur_ui_control_invalidate(&slider->control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_set_reversed(sulfur_ui_slider *slider,
                                            bool reversed)
{
    if (slider == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (slider->dragging) {
        sulfur_status status = sulfur_ui_control_cancel(&slider->control, 0U);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    slider->reversed = reversed;
    sulfur_ui_control_invalidate(&slider->control);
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
        sulfur_status status = sulfur_ui_control_cancel(&slider->control, 0U);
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
    return sulfur_ui_style_set(&slider->control, &slider->style, style);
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
        sulfur_status status = sulfur_ui_control_cancel(&slider->control, 0U);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    slider->track_thickness = track_thickness;
    slider->handle_width = handle_width;
    slider->handle_height = handle_height;
    sulfur_ui_control_invalidate(&slider->control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_slider_measure(const sulfur_ui_slider *slider,
    double *width, double *height)
{
    return sulfur_ui_control_measure(slider == NULL ? NULL : &slider->control, width, height);
}

static sulfur_status slider_measure(const sulfur_ui_control *control, double *width, double *height)
{
    const sulfur_ui_slider *slider = (const sulfur_ui_slider *)control;
    bool horizontal = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL;
    sulfur_ui_insets padding = sulfur_ui_control_padding(control);
    *width = fmax(horizontal ? 160.0 : 32.0, slider->handle_width) +
        padding.left + padding.right;
    *height = fmax(horizontal ? 32.0 : 160.0, slider->handle_height) +
        padding.top + padding.bottom;
    return SULFUR_STATUS_SUCCESS;
}

static void slider_axis(const sulfur_ui_slider *slider, double *start,
                        double *travel)
{
    const sulfur_ui_control *control = &slider->control;
    sulfur_ui_insets padding = sulfur_ui_control_padding(control);
    double origin = 0.0;
    double extent = 0.0;
    double leading = 0.0;
    double trailing = 0.0;
    double handle_extent = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL
        ? slider->handle_width : slider->handle_height;
    if (slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL) {
        origin = control->bounds.x;
        extent = control->bounds.width;
        leading = padding.left;
        trailing = padding.right;
    } else {
        origin = control->bounds.y;
        extent = control->bounds.height;
        leading = padding.top;
        trailing = padding.bottom;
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
    double fraction = sulfur_ui_axis_drag_fraction(coordinate, slider->drag_offset, start, travel);
    if (slider->reversed) {
        fraction = 1.0 - fraction;
    }
    if (slider->orientation == SULFUR_UI_SLIDER_VERTICAL) {
        fraction = 1.0 - fraction;
    }
    return slider->minimum + fraction * (slider->maximum - slider->minimum);
}

static sulfur_status slider_drag(sulfur_ui_slider *slider, double x, double y, uint64_t timestamp);

static sulfur_status slider_begin(sulfur_ui_slider *slider, double x, double y,
    sulfur_ui_activation_source source, uint64_t timestamp)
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
        ? y - (slider->control.bounds.y +
               slider->control.bounds.height * 0.5)
        : x - (slider->control.bounds.x +
               slider->control.bounds.width * 0.5);
    bool on_handle = fabs(coordinate - center) <= handle_along * 0.5 &&
                     fabs(perpendicular) <= handle_across * 0.5;
    slider->dragging = true;
    slider->drag_source = source;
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
    return slider_drag(slider, x, y, timestamp);
}

static sulfur_status slider_drag(sulfur_ui_slider *slider, double x, double y, uint64_t timestamp)
{
    if (slider == NULL || !isfinite(x) || !isfinite(y)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!slider->dragging) {
        return SULFUR_STATUS_SUCCESS;
    }
    double coordinate = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL ? x : y;
    return slider_change(slider, slider_from_coordinate(slider, coordinate),
        slider->drag_source, timestamp,
        slider->update_mode == SULFUR_UI_SLIDER_COMMIT_ON_RELEASE, true);
}

static sulfur_status sulfur_ui_slider_finish(sulfur_ui_slider *slider, bool complete,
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
        sulfur_ui_mark_dirty(slider->control.context);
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

static sulfur_status sulfur_ui_slider_adjust(sulfur_ui_slider *slider, int direction,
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

static sulfur_status sulfur_ui_slider_wheel(sulfur_ui_slider *slider, double delta,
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

static sulfur_status sulfur_ui_slider_key(sulfur_ui_slider *slider, uint32_t code,
    uint64_t timestamp, bool *handled)
{
    if (slider == NULL || handled == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_input_bindings *bindings =
        &slider->control.context->config.bindings;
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

static sulfur_status slider_artwork(sulfur_ui_slider *slider, sulfur_ui_slider_layer layer,
    sulfur_graphics_target *target, sulfur_ui_rect bounds, double scale,
    sulfur_graphics_color tint, sulfur_graphics_color fallback, double radius)
{
    sulfur_ui_visual state = sulfur_ui_control_visual(&slider->control, slider->dragging, false);
    sulfur_ui_skin *skin = sulfur_ui_skin_active(&state, slider->skins[layer]);
    if (layer == SULFUR_UI_SLIDER_FOCUS_INDICATOR &&
        slider->skins[layer][SULFUR_UI_VISUAL_FOCUS].document != NULL) {
        skin = &slider->skins[layer][SULFUR_UI_VISUAL_FOCUS];
    }
    if (skin != NULL) {
        return sulfur_ui_skin_draw(slider->control.context, skin, bounds,
                                    target, scale, tint);
    }
    if (fallback.alpha == 0.0f) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (layer == SULFUR_UI_SLIDER_FOCUS_INDICATOR) {
        return sulfur_graphics_stroke_rect(target, (float)bounds.x, (float)bounds.y,
            (float)bounds.width, (float)bounds.height, 2.0f, fallback);
    }
    return sulfur_graphics_fill_rounded_rect(target, (float)bounds.x, (float)bounds.y,
        (float)bounds.width, (float)bounds.height, (float)radius, fallback);
}

static sulfur_status slider_render(sulfur_ui_control *control,
    sulfur_graphics_target *target, double scale)
{
    sulfur_ui_slider *slider = (sulfur_ui_slider *)control;
    sulfur_ui_rect bounds = slider->control.bounds;
    if (bounds.width <= 0.0 || bounds.height <= 0.0) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (fabs(bounds.x) > FLT_MAX * 0.25 ||
        fabs(bounds.y) > FLT_MAX * 0.25 ||
        bounds.width > FLT_MAX * 0.25 ||
        bounds.height > FLT_MAX * 0.25) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_ui_visual state = sulfur_ui_control_visual(control, slider->dragging, false);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_ui_style_values values = {0};
    sulfur_ui_style_resolve(slider->control.context->theme,
        &slider->style, &state, &values);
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
    bool horizontal = slider->orientation == SULFUR_UI_SLIDER_HORIZONTAL;
    double cross = horizontal ? bounds.y + bounds.height * 0.5 : bounds.x + bounds.width * 0.5;
    sulfur_ui_rect track_bounds = horizontal
        ? (sulfur_ui_rect){start - half_along, cross - thickness * 0.5, travel + handle_along, thickness}
        : (sulfur_ui_rect){cross - thickness * 0.5, start - half_along, thickness, travel + handle_along};
    double fill_length = fabs(fill_end - fill_start);
    double fill_origin = fmin(fill_end, fill_start);
    sulfur_ui_rect fill_bounds = horizontal
        ? (sulfur_ui_rect){fill_origin, track_bounds.y, fill_length, thickness}
        : (sulfur_ui_rect){track_bounds.x, fill_origin, thickness, fill_length};
    sulfur_ui_rect handle_bounds = horizontal
        ? (sulfur_ui_rect){center - half_along, cross - slider->handle_height * 0.5,
                           slider->handle_width, slider->handle_height}
        : (sulfur_ui_rect){cross - slider->handle_width * 0.5, center - half_along,
                           slider->handle_width, slider->handle_height};
    sulfur_graphics_color tint = {1, 1, 1, (float)values.opacity};
    sulfur_graphics_color clear = {0};
    status = slider_artwork(slider, SULFUR_UI_SLIDER_BACKGROUND, target, bounds, scale,
                            tint, clear, 0.0);
    if (status == SULFUR_STATUS_SUCCESS && slider->draw_track != NULL) {
        status = slider->draw_track(slider, target, track_bounds, start, travel);
        has_fill = false;
    } else if (status == SULFUR_STATUS_SUCCESS) {
        status = slider_artwork(slider, SULFUR_UI_SLIDER_TRACK, target, track_bounds, scale,
                                tint, track, thickness * 0.5);
    }
    if (status == SULFUR_STATUS_SUCCESS && has_fill && fill_length > 0.0) {
        sulfur_ui_skin *fill_skin = sulfur_ui_skin_active(&state,
            slider->skins[SULFUR_UI_SLIDER_FILLED_TRACK]);
        if (fill_skin == NULL) {
            status = sulfur_graphics_fill_rounded_rect(target, (float)fill_bounds.x,
                (float)fill_bounds.y, (float)fill_bounds.width, (float)fill_bounds.height,
                (float)(thickness * 0.5), fill);
        } else {
            float x, y, width, height;
            status = sulfur_graphics_get_clip_mapped(target, &x, &y, &width, &height);
            if (status == SULFUR_STATUS_SUCCESS) {
                double left = fmax(x, fill_bounds.x);
                double top = fmax(y, fill_bounds.y);
                double right = fmin(x + width, fill_bounds.x + fill_bounds.width);
                double bottom = fmin(y + height, fill_bounds.y + fill_bounds.height);
                if (right > left && bottom > top) {
                    status = sulfur_graphics_set_clip_mapped(target, (float)left, (float)top,
                        (float)(right - left), (float)(bottom - top));
                    if (status == SULFUR_STATUS_SUCCESS) {
                        status = sulfur_ui_skin_draw(slider->control.context, fill_skin,
                            track_bounds, target, scale, tint);
                        sulfur_status restored = sulfur_graphics_set_clip_mapped(target, x, y, width, height);
                        if (status == SULFUR_STATUS_SUCCESS) {
                            status = restored;
                        }
                    }
                }
            }
        }
    }

    sulfur_graphics_font *font = values.font;
    if (status == SULFUR_STATUS_SUCCESS && font == NULL &&
        ((slider->show_tick_labels && slider->tick_count > 0U) || slider->show_value)) {
        status = sulfur_graphics_get_default_font(slider->control.context->config.graphics, &font);
    }
    float label_size = (float)fmin(values.font_size, 11.0);
    sulfur_graphics_color text = values.text;
    text.alpha *= (float)values.opacity;
    sulfur_graphics_text_shadow shadow = values.text_shadow;
    shadow.color.alpha *= (float)values.opacity;
    double tick_cross = cross + thickness * 0.5 + 2.0;
    for (uint32_t i = 0U; status == SULFUR_STATUS_SUCCESS && i < slider->tick_count; ++i) {
        double t = (double)i / (double)(slider->tick_count - 1U);
        double value = i + 1U == slider->tick_count ? slider->maximum :
                       slider->minimum + t * (slider->maximum - slider->minimum);
        double along = start + slider_fraction(slider, value) * travel;
        sulfur_ui_rect tick = horizontal ? (sulfur_ui_rect){along - 1.0, tick_cross, 2.0, 4.0}
                                         : (sulfur_ui_rect){tick_cross, along - 1.0, 4.0, 2.0};
        status = slider_artwork(slider, SULFUR_UI_SLIDER_TICK, target, tick, scale,
                                tint, track, 0.0);
        if (status == SULFUR_STATUS_SUCCESS && slider->show_tick_labels) {
            char label[32];
            (void)snprintf(label, sizeof(label), "%.6g", value);
            status = sulfur_graphics_draw_text_shadow(target, font, label,
                (float)(horizontal ? along : tick_cross + 6.0),
                (float)(horizontal ? tick_cross + 6.0 + label_size : along + label_size * 0.35),
                label_size, 0.0f, horizontal ? SULFUR_GRAPHICS_TEXT_CENTER
                                             : SULFUR_GRAPHICS_TEXT_LEFT, &shadow);
        }
        if (status == SULFUR_STATUS_SUCCESS && slider->show_tick_labels) {
            char label[32];
            (void)snprintf(label, sizeof(label), "%.6g", value);
            status = sulfur_graphics_draw_font_text(target, font, label,
                (float)(horizontal ? along : tick_cross + 6.0),
                (float)(horizontal ? tick_cross + 6.0 + label_size : along + label_size * 0.35),
                label_size, 0.0f, horizontal ? SULFUR_GRAPHICS_TEXT_CENTER
                                             : SULFUR_GRAPHICS_TEXT_LEFT, text);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = slider_artwork(slider, SULFUR_UI_SLIDER_HANDLE, target, handle_bounds, scale,
                                tint, handle, fmin(slider->handle_width, slider->handle_height) * 0.5);
    }
    if (status == SULFUR_STATUS_SUCCESS && slider->show_value) {
        char label[32];
        (void)snprintf(label, sizeof(label), "%.6g", slider_display(slider));
        status = sulfur_graphics_draw_text_shadow(target, font, label,
            (float)bounds.x, (float)(bounds.y + label_size),
            label_size, (float)bounds.width, SULFUR_GRAPHICS_TEXT_RIGHT, &shadow);
        status = status != SULFUR_STATUS_SUCCESS ? status : sulfur_graphics_draw_font_text(target, font, label,
            (float)bounds.x, (float)(bounds.y + label_size),
            label_size, (float)bounds.width, SULFUR_GRAPHICS_TEXT_RIGHT, text);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = slider_artwork(slider, SULFUR_UI_SLIDER_FOREGROUND, target, bounds, scale,
                                tint, clear, 0.0);
    }
    if (status == SULFUR_STATUS_SUCCESS && state.focus_visible) {
        sulfur_ui_rect focus_bounds = {
            bounds.x - 2.0, bounds.y - 2.0, bounds.width + 4.0, bounds.height + 4.0,
        };
        status = slider_artwork(slider, SULFUR_UI_SLIDER_FOCUS_INDICATOR, target,
                                focus_bounds, scale, tint, values.focus, 0.0);
    }
    return status;
}


static sulfur_status slider_interact(sulfur_ui_control *control,
    const sulfur_ui_interaction *interaction, bool *handled)
{
    sulfur_ui_slider *slider = (sulfur_ui_slider *)control;
    sulfur_ui_context *context = control->context;
    sulfur_ui_activation_source source = interaction->source;
    uint64_t timestamp = interaction->timestamp;
    *handled = true;
    if (interaction->kind == SULFUR_UI_INTERACTION_BEGIN) {
        sulfur_status status = sulfur_ui_queue(context, control, SULFUR_UI_PRESSED, source, timestamp);
        sulfur_ui_mark_dirty(context);
        return status == SULFUR_STATUS_SUCCESS
            ? slider_begin(slider, interaction->x, interaction->y, source, timestamp) : status;
    }
    if (interaction->kind == SULFUR_UI_INTERACTION_MOVE) {
        return slider_drag(slider, interaction->x, interaction->y, timestamp);
    }
    bool complete = interaction->kind == SULFUR_UI_INTERACTION_RELEASE;
    sulfur_ui_mark_dirty(context);
    sulfur_status status = sulfur_ui_slider_finish(slider, complete, timestamp);
    return status == SULFUR_STATUS_SUCCESS
        ? sulfur_ui_queue(context, control, complete ? SULFUR_UI_RELEASED : SULFUR_UI_CANCELLED,
            source, timestamp) : status;
}

static sulfur_status slider_input(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled)
{
    sulfur_ui_slider *slider = (sulfur_ui_slider *)control;
    if (source == SULFUR_UI_SOURCE_POINTER && event->kind == SULFUR_INPUT_SCROLLED &&
        event->control_index == 0U) {
        return sulfur_ui_slider_wheel(slider, event->value, event->monotonic_ns, handled);
    }
    if (source == SULFUR_UI_SOURCE_KEYBOARD && (event->kind == SULFUR_INPUT_KEY_PRESSED ||
        event->kind == SULFUR_INPUT_KEY_REPEATED)) {
        return sulfur_ui_slider_key(slider, code, event->monotonic_ns, handled);
    }
    if (source == SULFUR_UI_SOURCE_CONTROLLER && event->kind == SULFUR_INPUT_BUTTON_PRESSED &&
        code != 0U) {
        const sulfur_ui_input_bindings *bindings = &control->context->config.bindings;
        bool page = code == bindings->slider_page_increase || code == bindings->slider_page_decrease;
        if (code == bindings->slider_increase || code == bindings->slider_decrease || page) {
            int direction = code == bindings->slider_increase || code == bindings->slider_page_increase
                ? 1 : -1;
            *handled = true;
            return sulfur_ui_slider_adjust(slider, direction, page, source, event->monotonic_ns);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static void slider_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    const sulfur_ui_slider *slider = (const sulfur_ui_slider *)control;
    info->has_numeric_value = true;
    info->minimum_value = slider->minimum;
    info->maximum_value = slider->maximum;
    info->current_value = slider->value;
    info->step_size = slider->step;
    info->vertical = slider->orientation == SULFUR_UI_SLIDER_VERTICAL;
}

static const sulfur_ui_control_ops slider_ops = {
    .destroy = slider_destroy,
    .release_graphics = slider_release_graphics,
    .measure = slider_measure,
    .render = slider_render,
    .accessibility = slider_accessibility,
    .interact = slider_interact,
    .input = slider_input,
};
