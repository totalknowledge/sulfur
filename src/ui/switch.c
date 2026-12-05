#define _POSIX_C_SOURCE 200809L

#include "ui/ui_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct sulfur_ui_switch {
    sulfur_ui_binary binary;
    sulfur_ui_switch_geometry geometry;
    sulfur_ui_transition transition;
    uint64_t duration_ns;
    char *track_text[2];
    bool value;
};

const sulfur_event_type sulfur_ui_switch_event_type = {
    .size = sizeof(sulfur_ui_switch_event),
};

static const sulfur_ui_control_ops switch_ops;

sulfur_status sulfur_ui_switch_create(sulfur_ui_context *context, sulfur_ui_switch **control)
{
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *control = NULL;
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_switch *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->geometry = (sulfur_ui_switch_geometry){
        .track_width = 42.0, .track_height = 24.0, .track_radius = 12.0, .track_border_width = 1.0,
        .thumb_width = 18.0, .thumb_height = 18.0, .thumb_radius = 9.0, .thumb_spacing = 2.0, .gap = 8.0,
    };
    created->duration_ns = 150000000U;
    sulfur_status status = sulfur_ui_binary_init(context, &created->binary, &switch_ops,
        SULFUR_UI_ROLE_SWITCH, (sulfur_ui_indicator){.width = 42.0, .height = 24.0, .gap = 8.0},
        (1U << SULFUR_UI_ARTWORK_TRACK) | (1U << SULFUR_UI_ARTWORK_THUMB) |
        (1U << SULFUR_UI_ARTWORK_TRACK_CONTENT));
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    *control = created;
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_ui_control *sulfur_ui_switch_control(sulfur_ui_switch *control)
{
    return control == NULL ? NULL : &control->binary.control;
}

void sulfur_ui_switch_destroy(sulfur_ui_switch *control)
{
    sulfur_ui_control_destroy(sulfur_ui_switch_control(control));
}

bool sulfur_ui_switch_get_value(const sulfur_ui_switch *control)
{
    return control != NULL && control->value;
}

static sulfur_status change_value(sulfur_ui_switch *control, bool value, bool notify,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_control *shared = sulfur_ui_switch_control(control);
    if (shared == NULL || shared->destroying) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (control->value == value) {
        return SULFUR_STATUS_SUCCESS;
    }
    bool previous = control->value;
    control->value = value;
    sulfur_ui_context *context = shared->context;
    sulfur_status status = sulfur_ui_transition_start(shared, &control->transition,
        value ? 1.0 : 0.0, control->duration_ns);
    sulfur_ui_control_redraw(shared);
    if (notify) {
        sulfur_ui_switch_event event = {
            .context_id = context->config.context_id, .control_id = shared->id,
            .previous = previous, .value = value, .source = source,
            .monotonic_ns = timestamp == 0U ? sulfur_ui_monotonic_ns() : timestamp,
        };
        sulfur_status queued = sulfur_event_enqueue(context->config.events, &sulfur_ui_switch_event_type, &event);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = queued;
        }
    }
    sulfur_ui_notify_dirty(context);
    return status;
}

sulfur_status sulfur_ui_switch_set_value(sulfur_ui_switch *control, bool value, bool notify)
{
    return change_value(control, value, notify, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
}

sulfur_status sulfur_ui_switch_toggle(sulfur_ui_switch *control)
{
    return sulfur_ui_switch_set_value(control, !sulfur_ui_switch_get_value(control), true);
}

sulfur_status sulfur_ui_switch_set_geometry(sulfur_ui_switch *control, const sulfur_ui_switch_geometry *geometry)
{
    if (control == NULL || geometry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double dimensions[] = {
        geometry->track_width, geometry->track_height, geometry->track_radius, geometry->track_border_width,
        geometry->thumb_width, geometry->thumb_height, geometry->thumb_radius, geometry->thumb_spacing, geometry->gap,
    };
    for (size_t i = 0U; i < sizeof dimensions / sizeof dimensions[0]; ++i) {
        if (!isfinite(dimensions[i]) || dimensions[i] < 0.0 || dimensions[i] > INT32_MAX) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    double inset = geometry->track_border_width + geometry->thumb_spacing;
    if (geometry->thumb_width <= 0.0 || geometry->thumb_height <= 0.0 ||
        geometry->thumb_width >= geometry->track_width - 2.0 * inset ||
        geometry->thumb_height > geometry->track_height - 2.0 * inset ||
        geometry->track_radius > fmin(geometry->track_width, geometry->track_height) * 0.5 ||
        geometry->thumb_radius > fmin(geometry->thumb_width, geometry->thumb_height) * 0.5) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    control->geometry = *geometry;
    control->binary.indicator.width = geometry->track_width;
    control->binary.indicator.height = geometry->track_height;
    control->binary.indicator.gap = geometry->gap;
    sulfur_ui_control_invalidate(&control->binary.control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_switch_set_track_text(sulfur_ui_switch *control, const char *off, const char *on)
{
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    char *off_copy = off == NULL ? NULL : strdup(off);
    char *on_copy = on == NULL ? NULL : strdup(on);
    if ((off != NULL && off_copy == NULL) || (on != NULL && on_copy == NULL)) {
        free(off_copy);
        free(on_copy);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    free(control->track_text[0]);
    free(control->track_text[1]);
    control->track_text[0] = off_copy;
    control->track_text[1] = on_copy;
    sulfur_ui_control_redraw(&control->binary.control);
    sulfur_ui_notify_dirty(control->binary.control.context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_switch_set_transition_duration(sulfur_ui_switch *control, uint64_t duration_ns)
{
    if (control == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    control->duration_ns = duration_ns;
    if (duration_ns == 0U && control->transition.control != NULL) {
        sulfur_ui_transition_stop(&control->transition);
        sulfur_ui_control_redraw(&control->binary.control);
        sulfur_ui_notify_dirty(control->binary.control.context);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_switch_indicator(sulfur_ui_binary *binary, sulfur_ui_rect track,
    const sulfur_ui_visual *visual, const sulfur_ui_style_values *values,
    sulfur_graphics_target *target, double scale)
{
    sulfur_ui_switch *control = (sulfur_ui_switch *)binary;
    const sulfur_ui_switch_geometry *geometry = &control->geometry;
    double inset = geometry->track_border_width + geometry->thumb_spacing;
    double travel = track.width - 2.0 * inset - geometry->thumb_width;
    sulfur_ui_rect thumb = {
        .x = track.x + inset + travel * sulfur_ui_transition_value(&control->transition),
        .y = track.y + (track.height - geometry->thumb_height) * 0.5,
        .width = geometry->thumb_width, .height = geometry->thumb_height,
    };
    bool drawn;
    sulfur_status status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_TRACK,
        visual, track, target, scale, values->opacity, &drawn);
    if (status == SULFUR_STATUS_SUCCESS && !drawn) {
        status = sulfur_ui_indicator_draw_surface(track, geometry->track_radius,
            geometry->track_border_width, values, target);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_TRACK_CONTENT,
            visual, track, target, scale, values->opacity, NULL);
    }
    char *text = control->track_text[visual->selected];
    if (status == SULFUR_STATUS_SUCCESS && text != NULL) {
        sulfur_ui_content label = {
            .text = text, .horizontal_alignment = SULFUR_UI_ALIGN_CENTER,
            .vertical_alignment = SULFUR_UI_ALIGN_CENTER,
        };
        sulfur_ui_style_values label_style = *values;
        label_style.font_size = fmin(values->font_size, track.height * 0.48);
        sulfur_ui_rect space = {track.x + inset, track.y, travel, track.height};
        if (!visual->selected) {
            space.x += geometry->thumb_width;
        }
        double width;
        double height;
        status = sulfur_ui_content_measure(&binary->control, &label, &label_style, &width, &height);
        if (status == SULFUR_STATUS_SUCCESS && width <= space.width && height <= space.height) {
            status = sulfur_ui_indicator_draw_label(&binary->control, &label, space, &label_style, target, scale);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_THUMB,
            visual, thumb, target, scale, values->opacity, &drawn);
    }
    if (status == SULFUR_STATUS_SUCCESS && !drawn) {
        sulfur_ui_style_values thumb_style = *values;
        thumb_style.background = (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f};
        status = sulfur_ui_indicator_draw_surface(thumb, geometry->thumb_radius,
            fmin(0.8, fmin(thumb.width, thumb.height) * 0.25), &thumb_style, target);
    }
    return status;
}

static sulfur_status switch_render(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    sulfur_ui_switch *value = (sulfur_ui_switch *)control->binary;
    return sulfur_ui_binary_render(control, target, scale, value->value, draw_switch_indicator);
}

static sulfur_status switch_activate(sulfur_ui_control *control, sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_switch *value = (sulfur_ui_switch *)control->binary;
    sulfur_status status = change_value(value, !value->value, true, source, timestamp);
    return status == SULFUR_STATUS_SUCCESS
        ? sulfur_ui_queue(control->context, control, SULFUR_UI_ACTIVATED, source, timestamp) : status;
}

static void switch_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    if (info->name == NULL) {
        info->name = control->content->text;
    }
    info->selected = ((const sulfur_ui_switch *)control->binary)->value;
}

static void switch_hidden(sulfur_ui_control *control)
{
    sulfur_ui_switch *value = (sulfur_ui_switch *)control->binary;
    sulfur_ui_transition_stop(&value->transition);
}

static void switch_destroy(sulfur_ui_control *control)
{
    sulfur_ui_switch *value = (sulfur_ui_switch *)control->binary;
    switch_hidden(control);
    free(value->track_text[0]);
    free(value->track_text[1]);
    sulfur_ui_binary_destroy(control);
}

static const sulfur_ui_control_ops switch_ops = {
    .destroy = switch_destroy,
    .release_graphics = sulfur_ui_binary_release_graphics,
    .measure = sulfur_ui_binary_measure,
    .render = switch_render,
    .accessibility = switch_accessibility,
    .interact = sulfur_ui_binary_interact,
    .input = sulfur_ui_press_input,
    .activate = switch_activate,
    .hidden = switch_hidden,
};
