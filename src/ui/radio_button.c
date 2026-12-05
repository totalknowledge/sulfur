#include "ui/ui_internal.h"

#include <math.h>
#include <stdlib.h>

struct sulfur_ui_radio_button {
    sulfur_ui_binary binary;
    double border_width;
    double mark_diameter;
};

static const sulfur_ui_control_ops radio_ops;

sulfur_status sulfur_ui_radio_button_create(sulfur_ui_context *context, sulfur_ui_radio_button **radio)
{
    if (radio == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *radio = NULL;
    if (context == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_radio_button *created = calloc(1U, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_ui_binary_init(context, &created->binary, &radio_ops,
        SULFUR_UI_ROLE_RADIO_BUTTON, (sulfur_ui_indicator){.width = 18.0, .height = 18.0, .gap = 8.0},
        (1U << SULFUR_UI_ARTWORK_INDICATOR) | (1U << SULFUR_UI_ARTWORK_SELECTION_MARK));
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    created->border_width = 1.5;
    created->mark_diameter = 8.0;
    *radio = created;
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_radio_button_destroy(sulfur_ui_radio_button *radio)
{
    sulfur_ui_control_destroy(sulfur_ui_radio_button_control(radio));
}

sulfur_ui_control *sulfur_ui_radio_button_control(sulfur_ui_radio_button *radio)
{
    return radio == NULL ? NULL : &radio->binary.control;
}

sulfur_status sulfur_ui_radio_button_set_group(sulfur_ui_radio_button *radio, sulfur_ui_selection_group *group)
{
    return sulfur_ui_selection_assign(sulfur_ui_radio_button_control(radio), group);
}

sulfur_ui_selection_group *sulfur_ui_radio_button_get_group(const sulfur_ui_radio_button *radio)
{
    return radio == NULL ? NULL : radio->binary.control.selection_group;
}

bool sulfur_ui_radio_button_is_selected(const sulfur_ui_radio_button *radio)
{
    return radio != NULL && sulfur_ui_selection_contains(&radio->binary.control);
}

sulfur_status sulfur_ui_radio_button_set_selected(sulfur_ui_radio_button *radio, bool selected, bool notify)
{
    sulfur_ui_control *control = sulfur_ui_radio_button_control(radio);
    if (control == NULL || control->destroying) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sulfur_ui_selection_contains(control) == selected) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (!selected && control->selection_group != NULL) {
        return sulfur_ui_selection_group_clear(control->selection_group, notify);
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (selected) {
        status = sulfur_ui_selection_activate(control, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U, notify);
    } else {
        control->standalone_selected = false;
        sulfur_ui_control_redraw(control);
    }
    sulfur_ui_notify_dirty(control->context);
    return status;
}

sulfur_status sulfur_ui_radio_button_set_indicator_geometry(sulfur_ui_radio_button *radio,
    double diameter, double border_width, double mark_diameter, double gap)
{
    if (radio == NULL || !isfinite(diameter) || diameter <= 0.0 || !isfinite(border_width) ||
        border_width < 0.0 || !isfinite(mark_diameter) || mark_diameter <= 0.0 ||
        mark_diameter > diameter - 2.0 * border_width || !isfinite(gap) || gap < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    radio->binary.indicator.width = diameter;
    radio->binary.indicator.height = diameter;
    radio->binary.indicator.gap = gap;
    radio->border_width = border_width;
    radio->mark_diameter = mark_diameter;
    sulfur_ui_control_invalidate(&radio->binary.control);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_radio_indicator(sulfur_ui_binary *binary, sulfur_ui_rect indicator,
    const sulfur_ui_visual *visual, const sulfur_ui_style_values *values,
    sulfur_graphics_target *target, double scale)
{
    sulfur_ui_radio_button *radio = (sulfur_ui_radio_button *)binary;
    bool drawn;
    sulfur_status status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_INDICATOR,
        visual, indicator, target, scale, values->opacity, &drawn);
    if (status == SULFUR_STATUS_SUCCESS && !drawn) {
        status = sulfur_ui_indicator_draw_surface(indicator, indicator.width * 0.5,
            radio->border_width, values, target);
    }
    double diameter = radio->mark_diameter;
    double inset = (indicator.width - diameter) * 0.5;
    sulfur_ui_rect mark = {indicator.x + inset, indicator.y + inset, diameter, diameter};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_artwork_draw(binary, SULFUR_UI_ARTWORK_SELECTION_MARK,
            visual, mark, target, scale, values->opacity, &drawn);
    }
    if (status == SULFUR_STATUS_SUCCESS && !drawn && visual->selected) {
        sulfur_graphics_color color = values->text;
        color.alpha *= (float)values->opacity;
        status = sulfur_graphics_fill_rounded_rect(target, (float)mark.x, (float)mark.y,
            (float)diameter, (float)diameter, (float)(diameter * 0.5), color);
    }
    return status;
}

static sulfur_status radio_render(sulfur_ui_control *control, sulfur_graphics_target *target, double scale)
{
    return sulfur_ui_binary_render(control, target, scale, sulfur_ui_selection_contains(control), draw_radio_indicator);
}

static sulfur_status radio_activate(sulfur_ui_control *control, sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_status status = sulfur_ui_selection_activate(control, source, timestamp, true);
    return status == SULFUR_STATUS_SUCCESS
        ? sulfur_ui_queue(control->context, control, SULFUR_UI_ACTIVATED, source, timestamp) : status;
}

static void radio_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    if (info->name == NULL) {
        info->name = control->content->text;
    }
    info->selected = sulfur_ui_selection_contains(control);
    info->group_id = sulfur_ui_selection_group_id(control->selection_group);
    info->group_size = sulfur_ui_selection_group_count(control->selection_group);
    info->position_in_group = sulfur_ui_selection_position(control);
}

static const sulfur_ui_control_ops radio_ops = {
    .destroy = sulfur_ui_binary_destroy,
    .release_graphics = sulfur_ui_binary_release_graphics,
    .measure = sulfur_ui_binary_measure,
    .render = radio_render,
    .accessibility = radio_accessibility,
    .interact = sulfur_ui_binary_interact,
    .input = sulfur_ui_press_input,
    .activate = radio_activate,
};
