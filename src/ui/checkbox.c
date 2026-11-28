#define _POSIX_C_SOURCE 200809L

#include "ui/ui_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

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
    sulfur_ui_context *context = checkbox->button->control.context;
    sulfur_ui_mark_dirty(context);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (notify) {
        sulfur_ui_checkbox_event event = {
            .context_id = context->config.context_id,
            .control_id = checkbox->button->control.id,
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

sulfur_status sulfur_ui_checkbox_create(sulfur_ui_context *context,
                                         sulfur_ui_checkbox **checkbox)
{
    if (context == NULL || checkbox == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *checkbox = NULL;
    sulfur_ui_checkbox *created = calloc(1U, sizeof(*created));
    if (created == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_ui_button *button = NULL;
    sulfur_status status = sulfur_ui_button_create(context, &button);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        return status;
    }
    created->button = button;
    created->indicator_width = 18.0;
    created->indicator_height = 18.0;
    created->indicator_radius = 4.0;
    created->indicator_border_width = 1.0;
    created->indicator_gap = 8.0;
    created->mark_width = 2.0;
    button->checkbox = created;
    button->horizontal_alignment = SULFUR_UI_ALIGN_START;
    button->style.states[SULFUR_UI_VISUAL_NORMAL].fields =
        SULFUR_UI_STYLE_PADDING | SULFUR_UI_STYLE_MIN_SIZE;
    button->style.states[SULFUR_UI_VISUAL_NORMAL].values.padding_x = 4.0;
    button->style.states[SULFUR_UI_VISUAL_NORMAL].values.padding_y = 4.0;
    button->style.states[SULFUR_UI_VISUAL_NORMAL].values.min_width = 0.0;
    button->style.states[SULFUR_UI_VISUAL_NORMAL].values.min_height = 0.0;
    button->control.bounds = (sulfur_ui_rect){0.0, 0.0, 26.0, 28.0};
    *checkbox = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_checkbox_destroy(sulfur_ui_checkbox *checkbox)
{
    if (checkbox != NULL) sulfur_ui_button_destroy(checkbox->button);
}

void sulfur_ui_checkbox_release(sulfur_ui_checkbox *checkbox)
{
    if (checkbox == NULL) return;
    for (size_t i = 0U; i < checkbox->skin_count; ++i) {
        sulfur_ui_skin_release(&checkbox->skins[i].skin);
    }
    free(checkbox->skins);
    free(checkbox);
}

void sulfur_ui_checkbox_release_resources(sulfur_ui_checkbox *checkbox)
{
    for (size_t i = 0U; i < checkbox->skin_count; ++i) {
        sulfur_ui_skin *skin = &checkbox->skins[i].skin;
        if (skin->texture != NULL) {
            (void)sulfur_graphics_texture_destroy(skin->texture);
            skin->texture = NULL;
        }
        skin->raster_width = 0U;
        skin->raster_height = 0U;
    }
}

sulfur_ui_control *sulfur_ui_checkbox_control(sulfur_ui_checkbox *checkbox)
{
    return checkbox == NULL ? NULL : &checkbox->button->control;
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

sulfur_status sulfur_ui_checkbox_activate_internal(sulfur_ui_checkbox *checkbox,
    sulfur_ui_activation_source source, uint64_t timestamp)
{
    return change_value(checkbox, next_value(checkbox), source, timestamp, true);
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
        : sulfur_ui_button_set_text(checkbox->button, text);
}

sulfur_status sulfur_ui_checkbox_set_image(sulfur_ui_checkbox *checkbox,
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    double width, double height)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_button_set_image(checkbox->button, texture, region,
            width, height);
}

sulfur_status sulfur_ui_checkbox_set_image_data(sulfur_ui_checkbox *checkbox,
                                                 const sulfur_image *image)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_button_set_image_data(checkbox->button, image);
}

sulfur_status sulfur_ui_checkbox_set_svg_icon(sulfur_ui_checkbox *checkbox,
    const sulfur_svg *document, double width, double height)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_button_set_svg_icon(checkbox->button, document,
            width, height);
}

sulfur_status sulfur_ui_checkbox_set_content_layout(sulfur_ui_checkbox *checkbox,
                                                     sulfur_ui_content_layout layout)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_button_set_content_layout(checkbox->button, layout);
}

sulfur_status sulfur_ui_checkbox_set_alignment(sulfur_ui_checkbox *checkbox,
    sulfur_ui_alignment horizontal, sulfur_ui_alignment vertical)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_button_set_alignment(checkbox->button, horizontal,
            vertical);
}

sulfur_status sulfur_ui_checkbox_set_style(sulfur_ui_checkbox *checkbox,
                                            const sulfur_ui_style *style)
{
    return checkbox == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_button_set_style(checkbox->button, style);
}

sulfur_status sulfur_ui_checkbox_set_placement(sulfur_ui_checkbox *checkbox,
                                                sulfur_ui_checkbox_placement placement)
{
    if (checkbox == NULL || placement < SULFUR_UI_CHECKBOX_LEADING ||
        placement > SULFUR_UI_CHECKBOX_BELOW) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    checkbox->placement = placement;
    sulfur_ui_mark_dirty(checkbox->button->control.context);
    sulfur_ui_notify_dirty(checkbox->button->control.context);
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
    sulfur_ui_mark_dirty(checkbox->button->control.context);
    sulfur_ui_notify_dirty(checkbox->button->control.context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_checkbox_measure(const sulfur_ui_checkbox *checkbox,
                                          double *width, double *height)
{
    if (checkbox == NULL || width == NULL || height == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_button *button = checkbox->button;
    sulfur_ui_button_state state = {0};
    (void)sulfur_ui_button_get_state(button, &state);
    state.selected = checkbox->value != SULFUR_UI_CHECKBOX_UNCHECKED;
    sulfur_ui_style_values values = {0};
    sulfur_ui_style_resolve(button->control.context->theme,
        &button->style, &state, &values);
    double content_width = 0.0;
    double content_height = 0.0;
    sulfur_status status = sulfur_ui_button_measure_content(button, &values,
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
    *width = fmax(values.min_width, *width + 2.0 * values.padding_x +
        button->control.padding.left + button->control.padding.right);
    *height = fmax(28.0, fmax(values.min_height,
        *height + 2.0 * values.padding_y +
        button->control.padding.top + button->control.padding.bottom));
    *width = fmax(*width, button->control.min_width);
    *height = fmax(*height, button->control.min_height);
    if (button->control.max_width > 0.0) *width = fmin(*width, button->control.max_width);
    if (button->control.max_height > 0.0) *height = fmin(*height, button->control.max_height);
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

static bool valid_insets(sulfur_ui_insets insets)
{
    return isfinite(insets.left) && isfinite(insets.top) &&
        isfinite(insets.right) && isfinite(insets.bottom) &&
        insets.left >= 0.0 && insets.top >= 0.0 &&
        insets.right >= 0.0 && insets.bottom >= 0.0;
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
        !valid_insets(nine_slice)) {
        sulfur_svg_destroy(owned);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    char *id = element_id == NULL ? NULL : strdup(element_id);
    if (element_id != NULL && id == NULL) {
        sulfur_svg_destroy(owned);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_ui_checkbox_skin_entry *entry = find_skin(checkbox, layer,
        value, appearance);
    if (entry == NULL) {
        if (checkbox->skin_count == checkbox->skin_capacity) {
            size_t capacity = checkbox->skin_capacity == 0U
                ? 4U : checkbox->skin_capacity * 2U;
            if (capacity < checkbox->skin_capacity ||
                capacity > SIZE_MAX / sizeof(*checkbox->skins)) {
                free(id);
                sulfur_svg_destroy(owned);
                return SULFUR_STATUS_INVALID_RANGE;
            }
            sulfur_ui_checkbox_skin_entry *grown = realloc(checkbox->skins,
                capacity * sizeof(*grown));
            if (grown == NULL) {
                free(id);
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
    } else {
        sulfur_ui_skin_release(&entry->skin);
    }
    entry->skin = (sulfur_ui_skin){
        .document = document, .owned_document = owned,
        .element_id = id, .sizing = sizing, .nine_slice = nine_slice,
    };
    sulfur_ui_mark_dirty(checkbox->button->control.context);
    sulfur_ui_notify_dirty(checkbox->button->control.context);
    return SULFUR_STATUS_SUCCESS;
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
        sulfur_ui_skin *skin = &checkbox->skins[i].skin;
        if (skin->texture != NULL) {
            sulfur_status status = sulfur_graphics_texture_destroy(skin->texture);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            skin->texture = NULL;
        }
    }
    sulfur_ui_mark_dirty(checkbox->button->control.context);
    sulfur_ui_notify_dirty(checkbox->button->control.context);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_entry(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_skin_entry *entry, sulfur_ui_rect bounds,
    sulfur_graphics_target *target, double scale, float opacity)
{
    return sulfur_ui_skin_draw(checkbox->button->control.context, &entry->skin,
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

sulfur_status sulfur_ui_checkbox_render(sulfur_ui_checkbox *checkbox,
    sulfur_graphics_target *target, double scale)
{
    sulfur_ui_button *button = checkbox->button;
    sulfur_ui_rect bounds = button->control.bounds;
    if (bounds.width <= 0.0 || bounds.height <= 0.0) return SULFUR_STATUS_SUCCESS;
    sulfur_ui_button_state state = {0};
    (void)sulfur_ui_button_get_state(button, &state);
    state.selected = checkbox->value != SULFUR_UI_CHECKBOX_UNCHECKED;
    sulfur_ui_style_values values = {0};
    sulfur_ui_style_resolve(button->control.context->theme,
        &button->style, &state, &values);
    sulfur_ui_checkbox_appearance appearance = !state.enabled
        ? SULFUR_UI_CHECKBOX_DISABLED
        : state.pressed ? SULFUR_UI_CHECKBOX_PRESSED
        : state.hovered ? SULFUR_UI_CHECKBOX_HOVERED
        : SULFUR_UI_CHECKBOX_NORMAL;
    double left = values.padding_x + button->control.padding.left;
    double top = values.padding_y + button->control.padding.top;
    double right = values.padding_x + button->control.padding.right;
    double bottom = values.padding_y + button->control.padding.bottom;
    sulfur_ui_rect inner = {bounds.x + left, bounds.y + top,
        fmax(0.0, bounds.width - left - right),
        fmax(0.0, bounds.height - top - bottom)};
    bool has_content = (button->text != NULL && button->text[0] != '\0') ||
        (button->image_width > 0.0 && button->image_height > 0.0);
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
        status = sulfur_ui_button_draw_content(button, content, target, scale,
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
