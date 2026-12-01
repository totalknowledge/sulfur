#include "ui/ui_internal.h"

#include <math.h>
#include <stdlib.h>

const sulfur_event_type sulfur_ui_checkbox_event_type = {
    .size = sizeof(sulfur_ui_checkbox_event),
};

static bool valid_value(sulfur_ui_checkbox_value value)
{
    return value >= SULFUR_UI_CHECKBOX_UNCHECKED &&
           value <= SULFUR_UI_CHECKBOX_INDETERMINATE;
}

static sulfur_ui_checkbox_value next_value(const sulfur_ui_checkbox *checkbox)
{
    if (checkbox->three_state) {
        return checkbox->value == SULFUR_UI_CHECKBOX_UNCHECKED
            ? SULFUR_UI_CHECKBOX_CHECKED
            : checkbox->value == SULFUR_UI_CHECKBOX_CHECKED
                ? SULFUR_UI_CHECKBOX_INDETERMINATE
                : SULFUR_UI_CHECKBOX_UNCHECKED;
    }
    return checkbox->value == SULFUR_UI_CHECKBOX_CHECKED
        ? SULFUR_UI_CHECKBOX_UNCHECKED : SULFUR_UI_CHECKBOX_CHECKED;
}

static sulfur_status change_value(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_value value, sulfur_ui_activation_source source,
    uint64_t timestamp, bool notify)
{
    if (checkbox == NULL || !valid_value(value)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (checkbox->value == value) return SULFUR_STATUS_SUCCESS;
    sulfur_ui_checkbox_value previous = checkbox->value;
    checkbox->value = value;
    sulfur_ui_context *context = checkbox->control.context;
    sulfur_ui_mark_dirty(context);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (notify) {
        sulfur_ui_checkbox_event event = {
            .context_id = context->config.context_id,
            .control_id = checkbox->control.id,
            .previous = previous,
            .value = value,
            .source = source,
            .monotonic_ns = timestamp,
        };
        status = sulfur_event_enqueue(context->config.events,
            &sulfur_ui_checkbox_event_type, &event);
    }
    sulfur_ui_notify_dirty(context);
    return status;
}

static const sulfur_ui_control_ops checkbox_ops;

sulfur_status sulfur_ui_checkbox_create(sulfur_ui_context *context,
                                         sulfur_ui_checkbox **checkbox)
{
    if (context == NULL || checkbox == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *checkbox = NULL;
    sulfur_ui_checkbox *created = calloc(1U, sizeof(*created));
    if (created == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = sulfur_ui_control_register(context, &created->control,
        &checkbox_ops, SULFUR_UI_ROLE_CHECKBOX, (sulfur_ui_rect){0.0, 0.0, 26.0, 28.0});
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    created->indicator_width = 18.0;
    created->indicator_height = 18.0;
    created->indicator_radius = 4.0;
    created->indicator_border_width = 1.0;
    created->indicator_gap = 8.0;
    created->mark_width = 2.0;
    sulfur_ui_style_init(&created->style, SULFUR_UI_STYLE_STANDARD);
    created->content.vertical_alignment = SULFUR_UI_ALIGN_CENTER;
    created->content.horizontal_alignment = SULFUR_UI_ALIGN_START;
    created->style.states[SULFUR_UI_VISUAL_NORMAL].fields =
        SULFUR_UI_STYLE_PADDING | SULFUR_UI_STYLE_MIN_SIZE;
    created->style.states[SULFUR_UI_VISUAL_NORMAL].values.padding_x = 4.0;
    created->style.states[SULFUR_UI_VISUAL_NORMAL].values.padding_y = 4.0;
    created->style.states[SULFUR_UI_VISUAL_NORMAL].values.min_width = 0.0;
    created->style.states[SULFUR_UI_VISUAL_NORMAL].values.min_height = 0.0;
    *checkbox = created;
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_checkbox_destroy(sulfur_ui_checkbox *checkbox)
{
    if (checkbox != NULL) {
        sulfur_ui_control_destroy(&checkbox->control);
    }
}

static void checkbox_destroy(sulfur_ui_control *control)
{
    sulfur_ui_checkbox *checkbox = (sulfur_ui_checkbox *)control;
    for (size_t i = 0U; i < checkbox->skin_count; ++i) {
        sulfur_ui_skin_release(&checkbox->skins[i].skin);
    }
    free(checkbox->skins);
    sulfur_ui_content_release_texture(&checkbox->content);
    free(checkbox->content.text);
}

static void checkbox_release_graphics(sulfur_ui_control *control)
{
    sulfur_ui_checkbox *checkbox = (sulfur_ui_checkbox *)control;
    sulfur_ui_content_release_texture(&checkbox->content);
    for (size_t i = 0U; i < checkbox->skin_count; ++i) {
        sulfur_ui_skin_release_texture(&checkbox->skins[i].skin);
    }
}

sulfur_ui_control *sulfur_ui_checkbox_control(sulfur_ui_checkbox *checkbox)
{
    return checkbox == NULL ? NULL : &checkbox->control;
}

sulfur_status sulfur_ui_checkbox_get_value(const sulfur_ui_checkbox *checkbox,
                                            sulfur_ui_checkbox_value *value)
{
    if (checkbox == NULL || value == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *value = checkbox->value;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_checkbox_set_value(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_value value, bool notify)
{
    return change_value(checkbox, value, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U,
        notify);
}

sulfur_status sulfur_ui_checkbox_toggle(sulfur_ui_checkbox *checkbox)
{
    if (checkbox == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    return change_value(checkbox, next_value(checkbox),
        SULFUR_UI_SOURCE_PROGRAMMATIC, 0U, true);
}

static sulfur_status checkbox_activate(sulfur_ui_control *control,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    sulfur_ui_checkbox *checkbox = (sulfur_ui_checkbox *)control;
    sulfur_status status = change_value(checkbox, next_value(checkbox), source, timestamp, true);
    return status == SULFUR_STATUS_SUCCESS
        ? sulfur_ui_queue(control->context, control, SULFUR_UI_ACTIVATED, source, timestamp)
        : status;
}

sulfur_status sulfur_ui_checkbox_set_three_state(sulfur_ui_checkbox *checkbox,
                                                  bool enabled)
{
    if (checkbox == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    checkbox->three_state = enabled;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_checkbox_set_text(sulfur_ui_checkbox *checkbox,
                                           const char *text)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_content_set_text(&checkbox->control, &checkbox->content, text);
}

sulfur_status sulfur_ui_checkbox_set_image(sulfur_ui_checkbox *checkbox,
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    double width, double height)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_content_set_image(&checkbox->control, &checkbox->content, texture, region,
            width, height);
}

sulfur_status sulfur_ui_checkbox_set_image_data(sulfur_ui_checkbox *checkbox,
                                                 const sulfur_image *image)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_content_set_image_data(&checkbox->control, &checkbox->content, image);
}

sulfur_status sulfur_ui_checkbox_set_svg_icon(sulfur_ui_checkbox *checkbox,
    const sulfur_svg *document, double width, double height)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_content_set_svg_icon(&checkbox->control, &checkbox->content, document,
            width, height);
}

sulfur_status sulfur_ui_checkbox_set_content_layout(sulfur_ui_checkbox *checkbox,
                                                     sulfur_ui_content_layout layout)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_content_set_content_layout(&checkbox->control, &checkbox->content, layout);
}

sulfur_status sulfur_ui_checkbox_set_alignment(sulfur_ui_checkbox *checkbox,
    sulfur_ui_alignment horizontal, sulfur_ui_alignment vertical)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_content_set_alignment(&checkbox->control, &checkbox->content, horizontal,
            vertical);
}

sulfur_status sulfur_ui_checkbox_set_style(sulfur_ui_checkbox *checkbox,
                                            const sulfur_ui_style *style)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_style_set(&checkbox->control, &checkbox->style, style);
}

sulfur_status sulfur_ui_checkbox_set_placement(sulfur_ui_checkbox *checkbox,
                                                sulfur_ui_checkbox_placement placement)
{
    if (checkbox == NULL || placement < SULFUR_UI_CHECKBOX_LEADING ||
        placement > SULFUR_UI_CHECKBOX_BELOW) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    checkbox->placement = placement;
    sulfur_ui_control_invalidate(&checkbox->control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_checkbox_set_indicator_geometry(sulfur_ui_checkbox *checkbox,
    double width, double height, double radius, double border_width,
    double gap, double mark_width)
{
    if (checkbox == NULL || !isfinite(width) || !isfinite(height) ||
        !isfinite(radius) || !isfinite(border_width) || !isfinite(gap) ||
        !isfinite(mark_width) || width < 0.0 || height < 0.0 ||
        (width == 0.0) != (height == 0.0) || radius < 0.0 ||
        border_width < 0.0 || gap < 0.0 || mark_width < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    checkbox->indicator_width = width;
    checkbox->indicator_height = height;
    checkbox->indicator_radius = radius;
    checkbox->indicator_border_width = border_width;
    checkbox->indicator_gap = gap;
    checkbox->mark_width = mark_width;
    sulfur_ui_control_invalidate(&checkbox->control);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_checkbox_measure(const sulfur_ui_checkbox *checkbox,
    double *width, double *height)
{
    return sulfur_ui_control_measure(checkbox == NULL ? NULL : &checkbox->control, width, height);
}

static sulfur_status checkbox_measure(const sulfur_ui_control *control, double *width, double *height)
{
    const sulfur_ui_checkbox *checkbox = (const sulfur_ui_checkbox *)control;
    sulfur_ui_visual state = sulfur_ui_control_visual(control, checkbox->press.pressed,
        checkbox->value != SULFUR_UI_CHECKBOX_UNCHECKED);
    if (control->layout_parent != NULL) {
        state = (sulfur_ui_visual){.enabled = true};
    }
    sulfur_ui_style_values values = {0};
    sulfur_ui_style_resolve(checkbox->control.context->theme,
        &checkbox->style, &state, &values);
    double content_width = 0.0;
    double content_height = 0.0;
    sulfur_status status = sulfur_ui_content_measure(&checkbox->control, &checkbox->content, &values,
        &content_width, &content_height);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    double indicator_width = checkbox->indicator_width;
    double indicator_height = checkbox->indicator_height;
    bool has_content = content_width > 0.0 && content_height > 0.0;
    double gap = has_content && indicator_width > 0.0 ? checkbox->indicator_gap : 0.0;
    if (checkbox->placement == SULFUR_UI_CHECKBOX_LEADING ||
        checkbox->placement == SULFUR_UI_CHECKBOX_TRAILING) {
        *width = indicator_width + gap + content_width;
        *height = fmax(indicator_height, content_height);
    } else {
        *width = fmax(indicator_width, content_width);
        *height = indicator_height + gap + content_height;
    }
    sulfur_ui_insets padding = sulfur_ui_control_padding(control);
    *width = fmax(values.min_width, *width + 2.0 * values.padding_x +
        padding.left + padding.right);
    *height = fmax(28.0, fmax(values.min_height,
        *height + 2.0 * values.padding_y +
        padding.top + padding.bottom));
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_ui_checkbox_skin_entry *find_skin(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_layer layer, sulfur_ui_checkbox_value value,
    sulfur_ui_checkbox_appearance appearance)
{
    for (size_t i = 0U; i < checkbox->skin_count; ++i) {
        sulfur_ui_checkbox_skin_entry *entry = &checkbox->skins[i];
        if (entry->layer == layer && entry->value == value &&
            entry->appearance == appearance) return entry;
    }
    return NULL;
}

static sulfur_ui_checkbox_skin_entry *select_skin(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_layer layer, sulfur_ui_checkbox_appearance appearance)
{
    sulfur_ui_checkbox_skin_entry *entry = find_skin(checkbox, layer,
        checkbox->value, appearance);
    if (entry == NULL && appearance != SULFUR_UI_CHECKBOX_FOCUS) {
        entry = find_skin(checkbox, layer, checkbox->value,
            SULFUR_UI_CHECKBOX_NORMAL);
    }
    if (entry == NULL && checkbox->value != SULFUR_UI_CHECKBOX_UNCHECKED) {
        entry = find_skin(checkbox, layer, SULFUR_UI_CHECKBOX_UNCHECKED,
            appearance);
        if (entry == NULL && appearance != SULFUR_UI_CHECKBOX_FOCUS) {
            entry = find_skin(checkbox, layer, SULFUR_UI_CHECKBOX_UNCHECKED,
                SULFUR_UI_CHECKBOX_NORMAL);
        }
    }
    return entry;
}

static sulfur_status set_skin(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_layer layer, sulfur_ui_checkbox_value value,
    sulfur_ui_checkbox_appearance appearance, const sulfur_svg *document,
    sulfur_svg *owned, const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    if (checkbox == NULL || document == NULL ||
        layer < SULFUR_UI_CHECKBOX_INDICATOR ||
        layer > SULFUR_UI_CHECKBOX_OVERLAY || !valid_value(value) ||
        appearance < SULFUR_UI_CHECKBOX_NORMAL ||
        appearance > SULFUR_UI_CHECKBOX_FOCUS ||
        sizing < SULFUR_UI_SKIN_STRETCH || sizing > SULFUR_UI_SKIN_NINE_SLICE ||
        !sulfur_ui_valid_insets(nine_slice)) {
        sulfur_svg_destroy(owned);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_checkbox_skin_entry *entry = find_skin(checkbox, layer, value, appearance);
    if (entry != NULL) {
        return sulfur_ui_skin_replace(checkbox->control.context, &entry->skin,
            document, owned, element_id, sizing, nine_slice);
    }
    if (checkbox->skin_count == checkbox->skin_capacity) {
        size_t capacity = checkbox->skin_capacity == 0U ? 4U : checkbox->skin_capacity * 2U;
        if (capacity < checkbox->skin_capacity || capacity > SIZE_MAX / sizeof(*checkbox->skins)) {
            sulfur_svg_destroy(owned);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_ui_checkbox_skin_entry *grown = realloc(checkbox->skins, capacity * sizeof(*grown));
        if (grown == NULL) {
            sulfur_svg_destroy(owned);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        checkbox->skins = grown;
        checkbox->skin_capacity = capacity;
    }
    entry = &checkbox->skins[checkbox->skin_count++];
    *entry = (sulfur_ui_checkbox_skin_entry){
        .layer = layer, .value = value, .appearance = appearance,
    };
    sulfur_status status = sulfur_ui_skin_replace(checkbox->control.context, &entry->skin,
        document, owned, element_id, sizing, nine_slice);
    if (status != SULFUR_STATUS_SUCCESS) {
        --checkbox->skin_count;
    }
    return status;
}

sulfur_status sulfur_ui_checkbox_set_skin_svg(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_layer layer, sulfur_ui_checkbox_value value,
    sulfur_ui_checkbox_appearance appearance, const sulfur_svg *document,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    return set_skin(checkbox, layer, value, appearance, document, NULL,
        element_id, sizing, nine_slice);
}

sulfur_status sulfur_ui_checkbox_set_skin_memory(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_layer layer, sulfur_ui_checkbox_value value,
    sulfur_ui_checkbox_appearance appearance, const void *data, size_t byte_count,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_memory(data, byte_count, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? set_skin(checkbox, layer, value, appearance, document, document,
            element_id, sizing, nine_slice) : status;
}

sulfur_status sulfur_ui_checkbox_set_skin_file(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_layer layer, sulfur_ui_checkbox_value value,
    sulfur_ui_checkbox_appearance appearance, const char *path,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_file(path, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? set_skin(checkbox, layer, value, appearance, document, document,
            element_id, sizing, nine_slice) : status;
}

sulfur_status sulfur_ui_checkbox_invalidate_skins(sulfur_ui_checkbox *checkbox)
{
    if (checkbox == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0U; i < checkbox->skin_count; ++i) {
        sulfur_ui_skin_release_texture(&checkbox->skins[i].skin);
    }
    sulfur_ui_control_invalidate(&checkbox->control);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_entry(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_skin_entry *entry, sulfur_ui_rect bounds,
    sulfur_graphics_target *target, double scale, float opacity)
{
    return sulfur_ui_skin_draw(checkbox->control.context, &entry->skin,
        bounds, target, scale,
        (sulfur_graphics_color){1.0f, 1.0f, 1.0f, opacity});
}

static sulfur_status draw_default_indicator(sulfur_ui_checkbox *checkbox,
    sulfur_ui_rect indicator, const sulfur_ui_style_values *values,
    sulfur_graphics_target *target)
{
    sulfur_graphics_color border = values->border;
    sulfur_graphics_color background = values->background;
    border.alpha *= (float)values->opacity;
    background.alpha *= (float)values->opacity;
    float radius = (float)fmin(checkbox->indicator_radius,
        fmin(indicator.width, indicator.height) * 0.5);
    sulfur_status status = sulfur_graphics_fill_rounded_rect(target,
        (float)indicator.x, (float)indicator.y,
        (float)indicator.width, (float)indicator.height, radius, border);
    double inset = checkbox->indicator_border_width;
    if (status == SULFUR_STATUS_SUCCESS &&
        indicator.width > 2.0 * inset && indicator.height > 2.0 * inset) {
        status = sulfur_graphics_fill_rounded_rect(target,
            (float)(indicator.x + inset), (float)(indicator.y + inset),
            (float)(indicator.width - 2.0 * inset),
            (float)(indicator.height - 2.0 * inset),
            fmaxf(0.0f, radius - (float)inset), background);
    }
    return status;
}

static sulfur_status draw_default_mark(sulfur_ui_checkbox *checkbox,
    sulfur_ui_rect indicator, const sulfur_ui_style_values *values,
    sulfur_graphics_target *target)
{
    if (checkbox->value == SULFUR_UI_CHECKBOX_UNCHECKED ||
        checkbox->mark_width == 0.0) return SULFUR_STATUS_SUCCESS;
    sulfur_graphics_color mark = values->image_tint;
    mark.alpha *= (float)values->opacity;
    float x = (float)indicator.x;
    float y = (float)indicator.y;
    float w = (float)indicator.width;
    float h = (float)indicator.height;
    float line = (float)checkbox->mark_width;
    if (checkbox->value == SULFUR_UI_CHECKBOX_INDETERMINATE) {
        return sulfur_graphics_stroke_line(target,
            x + w * 0.23f, y + h * 0.5f,
            x + w * 0.77f, y + h * 0.5f, line, mark);
    }
    sulfur_status status = sulfur_graphics_stroke_line(target,
        x + w * 0.21f, y + h * 0.52f,
        x + w * 0.43f, y + h * 0.72f, line, mark);
    return status == SULFUR_STATUS_SUCCESS
        ? sulfur_graphics_stroke_line(target,
            x + w * 0.43f, y + h * 0.72f,
            x + w * 0.79f, y + h * 0.29f, line, mark) : status;
}

static sulfur_status checkbox_render(sulfur_ui_control *control,
    sulfur_graphics_target *target, double scale)
{
    sulfur_ui_checkbox *checkbox = (sulfur_ui_checkbox *)control;
    sulfur_ui_rect bounds = checkbox->control.bounds;
    if (bounds.width <= 0.0 || bounds.height <= 0.0) return SULFUR_STATUS_SUCCESS;
    sulfur_ui_visual state = sulfur_ui_control_visual(control, checkbox->press.pressed,
        checkbox->value != SULFUR_UI_CHECKBOX_UNCHECKED);
    sulfur_ui_style_values values = {0};
    sulfur_ui_style_resolve(checkbox->control.context->theme,
        &checkbox->style, &state, &values);
    sulfur_ui_checkbox_appearance appearance = !state.enabled
        ? SULFUR_UI_CHECKBOX_DISABLED
        : state.pressed ? SULFUR_UI_CHECKBOX_PRESSED
        : state.hovered ? SULFUR_UI_CHECKBOX_HOVERED
        : SULFUR_UI_CHECKBOX_NORMAL;
    sulfur_ui_insets padding = sulfur_ui_control_padding(control);
    double left = values.padding_x + padding.left;
    double top = values.padding_y + padding.top;
    double right = values.padding_x + padding.right;
    double bottom = values.padding_y + padding.bottom;
    sulfur_ui_rect inner = {bounds.x + left, bounds.y + top,
        fmax(0.0, bounds.width - left - right),
        fmax(0.0, bounds.height - top - bottom)};
    bool has_content = (checkbox->content.text != NULL && checkbox->content.text[0] != '\0') ||
        (checkbox->content.image_width > 0.0 && checkbox->content.image_height > 0.0);
    double gap = has_content && checkbox->indicator_width > 0.0
        ? checkbox->indicator_gap : 0.0;
    sulfur_ui_rect indicator = {inner.x, inner.y,
        checkbox->indicator_width, checkbox->indicator_height};
    sulfur_ui_rect content = inner;
    if (checkbox->placement == SULFUR_UI_CHECKBOX_LEADING) {
        indicator.y += (inner.height - indicator.height) * 0.5;
        content.x += indicator.width + gap;
        content.width = fmax(0.0, content.width - indicator.width - gap);
    } else if (checkbox->placement == SULFUR_UI_CHECKBOX_TRAILING) {
        indicator.x += inner.width - indicator.width;
        indicator.y += (inner.height - indicator.height) * 0.5;
        content.width = fmax(0.0, content.width - indicator.width - gap);
    } else if (checkbox->placement == SULFUR_UI_CHECKBOX_ABOVE) {
        indicator.x += (inner.width - indicator.width) * 0.5;
        content.y += indicator.height + gap;
        content.height = fmax(0.0, content.height - indicator.height - gap);
    } else {
        indicator.x += (inner.width - indicator.width) * 0.5;
        indicator.y += inner.height - indicator.height;
        content.height = fmax(0.0, content.height - indicator.height - gap);
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_ui_checkbox_skin_entry *background = select_skin(checkbox,
        SULFUR_UI_CHECKBOX_BACKGROUND, appearance);
    if (background != NULL && background->skin.document != NULL) {
        status = draw_entry(checkbox, background, bounds, target, scale,
            (float)values.opacity);
    }
    sulfur_ui_checkbox_skin_entry *indicator_skin = select_skin(checkbox,
        SULFUR_UI_CHECKBOX_INDICATOR, appearance);
    if (status == SULFUR_STATUS_SUCCESS && indicator.width > 0.0 &&
        indicator.height > 0.0) {
        status = indicator_skin != NULL && indicator_skin->skin.document != NULL
            ? draw_entry(checkbox, indicator_skin, indicator, target, scale,
                (float)values.opacity)
            : draw_default_indicator(checkbox, indicator, &values, target);
    }
    sulfur_ui_checkbox_skin_entry *mark = select_skin(checkbox,
        SULFUR_UI_CHECKBOX_MARK, appearance);
    if (status == SULFUR_STATUS_SUCCESS && indicator.width > 0.0 &&
        indicator.height > 0.0) {
        if (mark != NULL && mark->skin.document != NULL) {
            status = draw_entry(checkbox, mark, indicator, target, scale,
                (float)values.opacity);
        } else if (indicator_skin == NULL ||
            indicator_skin->value != checkbox->value) {
            status = draw_default_mark(checkbox, indicator, &values, target);
        }
    }
    sulfur_ui_style_values content_values = values;
    content_values.padding_x = 0.0;
    content_values.padding_y = 0.0;
    if (status == SULFUR_STATUS_SUCCESS && has_content) {
        status = sulfur_ui_content_draw(&checkbox->control, &checkbox->content, content, (sulfur_ui_insets){0},
            target, scale,
            &content_values);
    }
    sulfur_ui_checkbox_skin_entry *overlay = select_skin(checkbox,
        SULFUR_UI_CHECKBOX_OVERLAY, appearance);
    if (status == SULFUR_STATUS_SUCCESS && overlay != NULL &&
        overlay->skin.document != NULL) {
        status = draw_entry(checkbox, overlay, bounds, target, scale,
            (float)values.opacity);
    }
    if (status == SULFUR_STATUS_SUCCESS && state.focus_visible) {
        sulfur_ui_checkbox_skin_entry *focus = select_skin(checkbox,
            SULFUR_UI_CHECKBOX_BACKGROUND, SULFUR_UI_CHECKBOX_FOCUS);
        if (focus != NULL && focus->skin.document != NULL) {
            status = draw_entry(checkbox, focus, bounds, target, scale, 1.0f);
        } else {
            focus = select_skin(checkbox, SULFUR_UI_CHECKBOX_INDICATOR,
                SULFUR_UI_CHECKBOX_FOCUS);
            if (focus != NULL && focus->skin.document != NULL) {
                status = draw_entry(checkbox, focus, indicator, target, scale, 1.0f);
            } else {
                double focus_width = values.focus_width;
                status = sulfur_graphics_stroke_rect(target,
                    (float)(indicator.x - focus_width),
                    (float)(indicator.y - focus_width),
                    (float)(indicator.width + 2.0 * focus_width),
                    (float)(indicator.height + 2.0 * focus_width),
                    (float)focus_width, values.focus);
            }
        }
    }
    return status;
}


static sulfur_status checkbox_interact(sulfur_ui_control *control,
    const sulfur_ui_interaction *interaction, bool *handled)
{
    sulfur_ui_checkbox *checkbox = (sulfur_ui_checkbox *)control;
    return sulfur_ui_press_interact(control, &checkbox->press, interaction, false, handled);
}

static void checkbox_accessibility(const sulfur_ui_control *control, sulfur_ui_accessibility *info)
{
    const sulfur_ui_checkbox *checkbox = (const sulfur_ui_checkbox *)control;
    if (info->name == NULL) {
        info->name = checkbox->content.text;
    }
    info->selected = checkbox->value == SULFUR_UI_CHECKBOX_CHECKED;
    info->mixed = checkbox->value == SULFUR_UI_CHECKBOX_INDETERMINATE;
}

static const sulfur_ui_control_ops checkbox_ops = {
    .destroy = checkbox_destroy,
    .release_graphics = checkbox_release_graphics,
    .measure = checkbox_measure,
    .render = checkbox_render,
    .accessibility = checkbox_accessibility,
    .interact = checkbox_interact,
    .input = sulfur_ui_press_input,
    .activate = checkbox_activate,
};
