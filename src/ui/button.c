#define _POSIX_C_SOURCE 200809L

#include "ui/ui_internal.h"
#include <sulfur/graphics_svg.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

void sulfur_ui_skin_release(sulfur_ui_skin *skin)
{
    if (skin->texture != NULL) {
        (void)sulfur_graphics_texture_destroy(skin->texture);
    }
    sulfur_svg_destroy(skin->owned_document);
    free(skin->element_id);
    *skin = (sulfur_ui_skin){0};
}

void sulfur_ui_button_release_resources(sulfur_ui_button *button)
{
    for (size_t i = 0U; i < SULFUR_UI_VISUAL_STATE_COUNT; ++i) {
        sulfur_ui_skin *layers[] = {&button->skins[i], &button->overlays[i]};
        for (size_t layer = 0U; layer < 2U; ++layer) {
            if (layers[layer]->texture != NULL) {
                (void)sulfur_graphics_texture_destroy(layers[layer]->texture);
                layers[layer]->texture = NULL;
            }
            layers[layer]->raster_width = 0U;
            layers[layer]->raster_height = 0U;
        }
    }
    if (button->cached_icon != NULL) {
        (void)sulfur_graphics_texture_destroy(button->cached_icon);
        button->cached_icon = NULL;
    }
    button->cached_icon_width = 0U;
    button->cached_icon_height = 0U;
    if (button->checkbox != NULL) {
        sulfur_ui_checkbox_release_resources(button->checkbox);
    }
    if (button->slider != NULL) {
        sulfur_ui_slider_release_resources(button->slider);
    }
}

static void release_icon(sulfur_ui_button *button)
{
    if (button->cached_icon != NULL) {
        (void)sulfur_graphics_texture_destroy(button->cached_icon);
        button->cached_icon = NULL;
    }
    button->cached_icon_width = 0U;
    button->cached_icon_height = 0U;
}

sulfur_status sulfur_ui_button_create(sulfur_ui_context *context,
                                       sulfur_ui_button **button)
{
    if (context == NULL || button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *button = NULL;
    if (context->next_control_id == UINT64_MAX) return SULFUR_STATUS_INVALID_RANGE;
    if (context->button_count == context->button_capacity) {
        size_t capacity = context->button_capacity == 0U
            ? 8U : context->button_capacity * 2U;
        if (capacity < context->button_capacity ||
            capacity > SIZE_MAX / sizeof(*context->buttons)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        sulfur_ui_button **grown = realloc(context->buttons,
            capacity * sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        context->buttons = grown;
        context->button_capacity = capacity;
    }
    sulfur_ui_button *created = calloc(1U, sizeof(*created));
    if (created == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    created->control.context = context;
    created->control.button = created;
    created->control.id = context->next_control_id++;
    created->control.bounds = (sulfur_ui_rect){0.0, 0.0, 34.0, 34.0};
    created->control.enabled = true;
    created->control.visible = true;
    created->control.focusable = true;
    created->content_layout = SULFUR_UI_CONTENT_TEXT_ONLY;
    created->horizontal_alignment = SULFUR_UI_ALIGN_CENTER;
    created->vertical_alignment = SULFUR_UI_ALIGN_CENTER;
    sulfur_ui_style_init(&created->style, SULFUR_UI_STYLE_STANDARD);
    context->buttons[context->button_count++] = created;
    sulfur_ui_mark_dirty(context);
    sulfur_ui_notify_dirty(context);
    *button = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_ui_button_destroy(sulfur_ui_button *button)
{
    if (button == NULL) return;
    sulfur_ui_context *context = button->control.context;
    sulfur_ui_stop_repeat(button);
    (void)sulfur_ui_cancel_button(button, 0U);
    if (context->focused == button) {
        context->focused = NULL;
        (void)sulfur_ui_queue(context, button, SULFUR_UI_FOCUS_LOST,
                              SULFUR_UI_SOURCE_KEYBOARD, 0U);
    }
    for (size_t i = context->button_count; i > 0U; --i) {
        if (context->buttons[i - 1U] == button) {
            memmove(&context->buttons[i - 1U], &context->buttons[i],
                (context->button_count - i) * sizeof(*context->buttons));
            --context->button_count;
            break;
        }
    }
    sulfur_ui_button_release_resources(button);
    for (size_t i = 0U; i < SULFUR_UI_VISUAL_STATE_COUNT; ++i) {
        sulfur_ui_skin_release(&button->skins[i]);
        sulfur_ui_skin_release(&button->overlays[i]);
    }
    if (button->checkbox != NULL) sulfur_ui_checkbox_release(button->checkbox);
    if (button->slider != NULL) sulfur_ui_slider_release(button->slider);
    sulfur_image_destroy(button->control.hit_mask);
    free(button->control.hit_element_id);
    free(button->control.accessible_name);
    free(button->control.description);
    free(button->text);
    free(button);
    sulfur_ui_mark_dirty(context);
    sulfur_ui_notify_dirty(context);
}

sulfur_ui_control *sulfur_ui_button_control(sulfur_ui_button *button)
{
    return button == NULL ? NULL : &button->control;
}

sulfur_status sulfur_ui_button_set_text(sulfur_ui_button *button, const char *text)
{
    if (button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    char *copy = text == NULL ? NULL : strdup(text);
    if (text != NULL && copy == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    free(button->text);
    button->text = copy;
    sulfur_ui_mark_dirty(button->control.context);
    sulfur_ui_notify_dirty(button->control.context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_set_image(sulfur_ui_button *button,
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    double width, double height)
{
    if (button == NULL || (texture != NULL && (region.width == 0U ||
        region.height == 0U)) || !isfinite(width) || !isfinite(height) ||
        width < 0.0 || height < 0.0) return SULFUR_STATUS_INVALID_ARGUMENT;
    release_icon(button);
    button->image_texture = texture;
    button->image_region = region;
    button->image_data = NULL;
    button->icon_svg = NULL;
    button->image_width = texture == NULL ? 0.0 : width;
    button->image_height = texture == NULL ? 0.0 : height;
    sulfur_ui_mark_dirty(button->control.context);
    sulfur_ui_notify_dirty(button->control.context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_set_image_data(sulfur_ui_button *button,
                                               const sulfur_image *image)
{
    if (button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_image_info info = {0};
    if (image != NULL) {
        sulfur_status status = sulfur_image_get_info(image, &info);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    release_icon(button);
    button->image_texture = NULL;
    button->image_data = image;
    button->icon_svg = NULL;
    button->image_width = info.width;
    button->image_height = info.height;
    sulfur_ui_mark_dirty(button->control.context);
    sulfur_ui_notify_dirty(button->control.context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_set_svg_icon(sulfur_ui_button *button,
    const sulfur_svg *document, double width, double height)
{
    if (button == NULL || !isfinite(width) || !isfinite(height) ||
        (document != NULL && (width <= 0.0 || height <= 0.0))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    release_icon(button);
    button->image_texture = NULL;
    button->image_data = NULL;
    button->icon_svg = document;
    button->image_width = document == NULL ? 0.0 : width;
    button->image_height = document == NULL ? 0.0 : height;
    sulfur_ui_mark_dirty(button->control.context);
    sulfur_ui_notify_dirty(button->control.context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_set_content_layout(sulfur_ui_button *button,
                                                    sulfur_ui_content_layout layout)
{
    if (button == NULL || layout < SULFUR_UI_CONTENT_TEXT_ONLY ||
        layout > SULFUR_UI_CONTENT_IMAGE_BELOW_TEXT) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    button->content_layout = layout;
    sulfur_ui_mark_dirty(button->control.context);
    sulfur_ui_notify_dirty(button->control.context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_set_alignment(sulfur_ui_button *button,
    sulfur_ui_alignment horizontal, sulfur_ui_alignment vertical)
{
    if (button == NULL || horizontal < SULFUR_UI_ALIGN_START ||
        horizontal > SULFUR_UI_ALIGN_END || vertical < SULFUR_UI_ALIGN_START ||
        vertical > SULFUR_UI_ALIGN_END) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    button->horizontal_alignment = horizontal;
    button->vertical_alignment = vertical;
    sulfur_ui_mark_dirty(button->control.context);
    sulfur_ui_notify_dirty(button->control.context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_set_style(sulfur_ui_button *button,
                                          const sulfur_ui_style *style)
{
    if (button == NULL || style == NULL ||
        style->variant < SULFUR_UI_STYLE_STANDARD ||
        style->variant > SULFUR_UI_STYLE_CIRCULAR) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t supported = SULFUR_UI_STYLE_BACKGROUND |
        SULFUR_UI_STYLE_BORDER | SULFUR_UI_STYLE_TEXT |
        SULFUR_UI_STYLE_IMAGE_TINT | SULFUR_UI_STYLE_FOCUS |
        SULFUR_UI_STYLE_RADIUS | SULFUR_UI_STYLE_OPACITY |
        SULFUR_UI_STYLE_FONT_SIZE | SULFUR_UI_STYLE_PADDING |
        SULFUR_UI_STYLE_GAP | SULFUR_UI_STYLE_MIN_SIZE |
        SULFUR_UI_STYLE_FOCUS_WIDTH | SULFUR_UI_STYLE_FONT;
    for (size_t i = 0U; i < SULFUR_UI_VISUAL_STATE_COUNT; ++i) {
        const sulfur_ui_style_override *override = &style->states[i];
        uint32_t fields = override->fields;
        const sulfur_ui_style_values *values = &override->values;
        if ((fields & ~supported) != 0U ||
            ((fields & SULFUR_UI_STYLE_RADIUS) &&
                (!isfinite(values->radius) || values->radius < 0.0)) ||
            ((fields & SULFUR_UI_STYLE_OPACITY) &&
                (!isfinite(values->opacity) || values->opacity < 0.0 ||
                 values->opacity > 1.0)) ||
            ((fields & SULFUR_UI_STYLE_FONT_SIZE) &&
                (!isfinite(values->font_size) || values->font_size <= 0.0)) ||
            ((fields & SULFUR_UI_STYLE_PADDING) &&
                (!isfinite(values->padding_x) || !isfinite(values->padding_y) ||
                 values->padding_x < 0.0 || values->padding_y < 0.0)) ||
            ((fields & SULFUR_UI_STYLE_GAP) &&
                (!isfinite(values->gap) || values->gap < 0.0)) ||
            ((fields & SULFUR_UI_STYLE_MIN_SIZE) &&
                (!isfinite(values->min_width) || !isfinite(values->min_height) ||
                 values->min_width < 0.0 || values->min_height < 0.0)) ||
            ((fields & SULFUR_UI_STYLE_FOCUS_WIDTH) &&
                (!isfinite(values->focus_width) || values->focus_width < 0.0))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const sulfur_graphics_color colors[] = {
            values->background, values->border, values->text,
            values->image_tint, values->focus,
        };
        const uint32_t color_fields[] = {
            SULFUR_UI_STYLE_BACKGROUND, SULFUR_UI_STYLE_BORDER,
            SULFUR_UI_STYLE_TEXT, SULFUR_UI_STYLE_IMAGE_TINT,
            SULFUR_UI_STYLE_FOCUS,
        };
        for (size_t color_index = 0U; color_index < 5U; ++color_index) {
            sulfur_graphics_color color = colors[color_index];
            if ((fields & color_fields[color_index]) != 0U &&
                (!isfinite(color.red) || !isfinite(color.green) ||
                 !isfinite(color.blue) || !isfinite(color.alpha) ||
                 color.red < 0.0f || color.red > 1.0f ||
                 color.green < 0.0f || color.green > 1.0f ||
                 color.blue < 0.0f || color.blue > 1.0f ||
                 color.alpha < 0.0f || color.alpha > 1.0f)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    button->style = *style;
    sulfur_ui_mark_dirty(button->control.context);
    sulfur_ui_notify_dirty(button->control.context);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_set_enabled(sulfur_ui_button *button, bool enabled)
{
    return button == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_control_set_enabled(&button->control, enabled);
}

sulfur_status sulfur_ui_button_set_visible(sulfur_ui_button *button, bool visible)
{
    return button == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_control_set_visible(&button->control, visible);
}

sulfur_status sulfur_ui_button_set_bounds(sulfur_ui_button *button,
                                           sulfur_ui_rect bounds)
{
    return button == NULL ? SULFUR_STATUS_INVALID_ARGUMENT
        : sulfur_ui_control_set_bounds(&button->control, bounds);
}

sulfur_status sulfur_ui_button_set_toggle(sulfur_ui_button *button, bool toggle)
{
    if (button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    button->toggle = toggle;
    return SULFUR_STATUS_SUCCESS;
}

static void repeat_activation(void *user)
{
    sulfur_ui_button *button = user;
    sulfur_ui_context *context = button->control.context;
    if (button->pressed && button->armed && button->control.enabled &&
        button->control.visible) {
        sulfur_ui_activation_source source = context->capture == button
            ? context->capture_source : SULFUR_UI_SOURCE_KEYBOARD;
        context->last_error = sulfur_ui_activate_internal(button, source, 0U);
        if (context->last_error == SULFUR_STATUS_SUCCESS) button->repeated = true;
        sulfur_ui_notify_dirty(context);
    }
}

sulfur_status sulfur_ui_start_repeat(sulfur_ui_button *button)
{
    sulfur_ui_context *context = button->control.context;
    if (button->repeat_interval_ns == 0U || context->config.loop == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = sulfur_event_loop_every(context->config.loop,
        button->repeat_interval_ns, repeat_activation, button,
        &button->repeat_timer);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_loop_reschedule_timer(context->config.loop,
            button->repeat_timer, button->repeat_delay_ns);
        if (status != SULFUR_STATUS_SUCCESS) sulfur_ui_stop_repeat(button);
    }
    return status;
}

void sulfur_ui_stop_repeat(sulfur_ui_button *button)
{
    if (button->repeat_timer != 0U) {
        (void)sulfur_event_loop_cancel_timer(button->control.context->config.loop,
            button->repeat_timer);
        button->repeat_timer = 0U;
    }
}

sulfur_status sulfur_ui_button_set_repeat(sulfur_ui_button *button,
    uint64_t delay_ns, uint64_t interval_ns)
{
    if (button == NULL || (interval_ns != 0U &&
        (delay_ns == 0U || button->control.context->config.loop == NULL))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_stop_repeat(button);
    button->repeat_delay_ns = delay_ns;
    button->repeat_interval_ns = interval_ns;
    if (interval_ns != 0U && button->pressed) {
        return sulfur_ui_start_repeat(button);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_set_selected(sulfur_ui_button *button, bool selected)
{
    if (button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (button->selected == selected) return SULFUR_STATUS_SUCCESS;
    button->selected = selected;
    sulfur_ui_mark_dirty(button->control.context);
    sulfur_status status = sulfur_ui_queue(button->control.context, button,
        SULFUR_UI_SELECTED_CHANGED, SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
    sulfur_ui_notify_dirty(button->control.context);
    return status;
}

sulfur_status sulfur_ui_button_set_default(sulfur_ui_button *button,
                                            bool default_action)
{
    if (button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    button->default_action = default_action;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_get_state(const sulfur_ui_button *button,
                                          sulfur_ui_button_state *state)
{
    if (button == NULL || state == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *state = (sulfur_ui_button_state){
        .hovered = button->hovered,
        .pressed = button->pressed,
        .armed = button->armed,
        .focused = button->control.focused,
        .focus_visible = button->control.focus_visible,
        .enabled = button->control.enabled,
        .visible = button->control.visible,
        .selected = button->selected,
        .default_action = button->default_action,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_measure_content(const sulfur_ui_button *button,
    const sulfur_ui_style_values *values, double *width, double *height)
{
    if (button == NULL || values == NULL || width == NULL || height == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double text_width = 0.0;
    if (button->text != NULL && button->text[0] != '\0') {
        float measured = 0.0f;
        sulfur_graphics_context *graphics = button->control.context->config.graphics;
        sulfur_status status = values->font != NULL
            ? sulfur_graphics_font_measure(values->font, button->text,
                (float)values->font_size, &measured)
            : graphics != NULL
                ? sulfur_graphics_text_measure(graphics, button->text,
                    (float)values->font_size, &measured)
                : SULFUR_STATUS_UNSUPPORTED;
        if (status == SULFUR_STATUS_SUCCESS) {
            text_width = measured;
        } else if (status == SULFUR_STATUS_UNSUPPORTED) {
            for (const unsigned char *p = (const unsigned char *)button->text;
                 *p != 0U; ++p) {
                if ((*p & 0xC0U) != 0x80U) text_width += values->font_size * 0.55;
            }
        } else {
            return status;
        }
    }
    double text_height = text_width == 0.0 ? 0.0 : values->font_size * 1.3;
    double image_width = button->image_width;
    double image_height = button->image_height;
    bool has_text = text_width > 0.0 &&
        button->content_layout != SULFUR_UI_CONTENT_IMAGE_ONLY;
    bool has_image = image_width > 0.0 && image_height > 0.0 &&
        button->content_layout != SULFUR_UI_CONTENT_TEXT_ONLY;
    double content_width = has_text ? text_width : 0.0;
    double content_height = has_text ? text_height : 0.0;
    if (has_image) {
        if (has_text && (button->content_layout == SULFUR_UI_CONTENT_IMAGE_ABOVE_TEXT ||
                         button->content_layout == SULFUR_UI_CONTENT_IMAGE_BELOW_TEXT)) {
            content_width = fmax(content_width, image_width);
            content_height += values->gap + image_height;
        } else {
            content_width += (has_text ? values->gap : 0.0) + image_width;
            content_height = fmax(content_height, image_height);
        }
    }
    *width = content_width;
    *height = content_height;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_measure(const sulfur_ui_button *button,
                                        double *width, double *height)
{
    if (button == NULL || width == NULL || height == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_ui_button_state state = {0};
    (void)sulfur_ui_button_get_state(button, &state);
    sulfur_ui_style_values values = {0};
    sulfur_ui_style_resolve(button->control.context->theme,
        &button->style, &state, &values);
    sulfur_status status = sulfur_ui_button_measure_content(button,
        &values, width, height);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    *width = fmax(values.min_width,
        *width + 2.0 * values.padding_x +
        button->control.padding.left + button->control.padding.right);
    *height = fmax(values.min_height,
        *height + 2.0 * values.padding_y +
        button->control.padding.top + button->control.padding.bottom);
    *width = fmax(*width, button->control.min_width);
    *height = fmax(*height, button->control.min_height);
    if (button->control.max_width > 0.0) *width = fmin(*width, button->control.max_width);
    if (button->control.max_height > 0.0) *height = fmin(*height, button->control.max_height);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_activate(sulfur_ui_button *button)
{
    if (button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_status status = sulfur_ui_activate_internal(button,
        SULFUR_UI_SOURCE_PROGRAMMATIC, 0U);
    sulfur_ui_notify_dirty(button->control.context);
    return status;
}

static bool valid_insets(sulfur_ui_insets insets)
{
    return isfinite(insets.left) && isfinite(insets.top) &&
           isfinite(insets.right) && isfinite(insets.bottom) &&
           insets.left >= 0.0 && insets.top >= 0.0 &&
           insets.right >= 0.0 && insets.bottom >= 0.0;
}

sulfur_status sulfur_ui_skin_replace(sulfur_ui_context *context, sulfur_ui_skin *skin,
    const sulfur_svg *document, sulfur_svg *owned, const char *element_id,
    sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    if (context == NULL || skin == NULL ||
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
    if (skin->texture != NULL) {
        sulfur_status status = sulfur_graphics_texture_destroy(skin->texture);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_svg_destroy(owned);
            free(id);
            return status;
        }
        skin->texture = NULL;
    }
    sulfur_ui_skin_release(skin);
    *skin = (sulfur_ui_skin){
        .document = document, .owned_document = owned,
        .element_id = id, .sizing = sizing, .nine_slice = nine_slice,
    };
    sulfur_ui_mark_dirty(context);
    sulfur_ui_notify_dirty(context);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status replace_skin(sulfur_ui_button *button, sulfur_ui_skin *slots,
    sulfur_ui_visual_state state, const sulfur_svg *document, sulfur_svg *owned,
    const char *element_id, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    if (button == NULL || state < SULFUR_UI_VISUAL_NORMAL || state >= SULFUR_UI_VISUAL_STATE_COUNT) {
        sulfur_svg_destroy(owned);
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return sulfur_ui_skin_replace(button->control.context, &slots[state], document,
                                   owned, element_id, sizing, nine_slice);
}

sulfur_status sulfur_ui_button_set_skin_svg(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const sulfur_svg *document,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    return replace_skin(button, button == NULL ? NULL : button->skins,
                         state, document, NULL, element_id,
                         sizing, nine_slice);
}

sulfur_status sulfur_ui_button_set_skin_memory(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const void *data, size_t byte_count,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_memory(data, byte_count, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? replace_skin(button, button == NULL ? NULL : button->skins,
            state, document, document, element_id,
            sizing, nine_slice) : status;
}

sulfur_status sulfur_ui_button_set_skin_file(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const char *path, const char *element_id,
    sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_file(path, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? replace_skin(button, button == NULL ? NULL : button->skins,
            state, document, document, element_id,
            sizing, nine_slice) : status;
}

sulfur_status sulfur_ui_button_set_overlay_svg(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const sulfur_svg *document,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    return replace_skin(button, button == NULL ? NULL : button->overlays,
                         state, document, NULL, element_id,
                         sizing, nine_slice);
}

sulfur_status sulfur_ui_button_set_overlay_memory(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const void *data, size_t byte_count,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice)
{
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_memory(data, byte_count, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? replace_skin(button, button == NULL ? NULL : button->overlays,
            state, document, document, element_id,
            sizing, nine_slice) : status;
}

sulfur_status sulfur_ui_button_set_overlay_file(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const char *path, const char *element_id,
    sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice)
{
    sulfur_svg *document = NULL;
    sulfur_status status = sulfur_svg_load_file(path, &document);
    return status == SULFUR_STATUS_SUCCESS
        ? replace_skin(button, button == NULL ? NULL : button->overlays,
            state, document, document, element_id,
            sizing, nine_slice) : status;
}

sulfur_status sulfur_ui_button_invalidate_skin(sulfur_ui_button *button)
{
    if (button == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0U; i < SULFUR_UI_VISUAL_STATE_COUNT; ++i) {
        sulfur_ui_skin *layers[] = {&button->skins[i], &button->overlays[i]};
        for (size_t layer = 0U; layer < 2U; ++layer) {
            if (layers[layer]->texture != NULL) {
                sulfur_status status = sulfur_graphics_texture_destroy(
                    layers[layer]->texture);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                layers[layer]->texture = NULL;
            }
        }
    }
    sulfur_ui_mark_dirty(button->control.context);
    sulfur_ui_notify_dirty(button->control.context);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status ensure_quad(sulfur_ui_context *context)
{
    if (context->quad != NULL) return SULFUR_STATUS_SUCCESS;
    const float positions[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const float texcoords[] = {0.0f, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.0f, 1.0f};
    const uint32_t indices[] = {0U, 1U, 2U, 0U, 2U, 3U};
    sulfur_graphics_geometry_desc desc = {
        .positions = positions, .position_components = 2U,
        .vertex_count = 4U, .texcoords = texcoords,
        .indices = indices, .index_count = 6U,
        .topology = SULFUR_GRAPHICS_TRIANGLES,
    };
    return sulfur_graphics_geometry_create(context->config.graphics,
        &desc, &context->quad);
}

static sulfur_status draw_texture(sulfur_ui_context *context,
    sulfur_graphics_target *target, sulfur_graphics_texture *texture,
    const sulfur_graphics_image_region *region, sulfur_graphics_filter filter,
    double x, double y, double width, double height, sulfur_graphics_color tint)
{
    if (width <= 0.0 || height <= 0.0) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = ensure_quad(context);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_mat4f mapping = sulfur_transform_compose_f32(
        sulfur_transform_translation_f32((sulfur_vec3f){(float)x, (float)y, 0.0f}),
        sulfur_transform_scale_f32((sulfur_vec3f){(float)width, (float)height, 1.0f}));
    status = sulfur_graphics_set_mapping(target, mapping);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_draw_textured(target, context->quad, texture,
            region, filter, tint);
    }
    sulfur_status restore = sulfur_graphics_set_mapping(target,
        sulfur_transform_scale_uniform_f32(1.0f));
    return status == SULFUR_STATUS_SUCCESS ? restore : status;
}

sulfur_ui_skin *sulfur_ui_skin_active(sulfur_ui_button *button,
    sulfur_ui_skin *slots)
{
    sulfur_ui_skin *skin = NULL;
    if (!button->control.enabled) {
        skin = &slots[SULFUR_UI_VISUAL_DISABLED];
    } else if (button->selected && button->pressed) {
        skin = &slots[SULFUR_UI_VISUAL_SELECTED_PRESSED];
    } else if (button->selected && button->hovered) {
        skin = &slots[SULFUR_UI_VISUAL_SELECTED_HOVERED];
    }
    if (skin == NULL || skin->document == NULL) {
        if (button->pressed) skin = &slots[SULFUR_UI_VISUAL_PRESSED];
        else if (button->hovered) skin = &slots[SULFUR_UI_VISUAL_HOVERED];
    }
    if ((skin == NULL || skin->document == NULL) && button->selected) {
        skin = &slots[SULFUR_UI_VISUAL_SELECTED];
    }
    if (skin == NULL || skin->document == NULL) {
        skin = &slots[SULFUR_UI_VISUAL_NORMAL];
    }
    return skin->document == NULL ? NULL : skin;
}

static sulfur_status ensure_skin_texture(sulfur_ui_context *context,
    sulfur_ui_skin *skin, sulfur_ui_rect bounds, double scale,
    double *draw_width, double *draw_height)
{
    sulfur_svg_info info = {0};
    sulfur_status status = sulfur_svg_get_info(skin->document, &info);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    *draw_width = bounds.width;
    *draw_height = bounds.height;
    double aspect = info.has_aspect_ratio ? info.aspect_ratio
        : bounds.width / bounds.height;
    if ((skin->sizing == SULFUR_UI_SKIN_CONTAIN ||
         skin->sizing == SULFUR_UI_SKIN_COVER) && aspect > 0.0) {
        double current = bounds.width / bounds.height;
        bool constrain_width = skin->sizing == SULFUR_UI_SKIN_CONTAIN
            ? aspect > current : aspect < current;
        if (constrain_width) *draw_height = bounds.width / aspect;
        else *draw_width = bounds.height * aspect;
    } else if (skin->sizing == SULFUR_UI_SKIN_NATURAL ||
               skin->sizing == SULFUR_UI_SKIN_NINE_SLICE) {
        if (!info.has_intrinsic_pixels) return SULFUR_STATUS_INVALID_RANGE;
        *draw_width = info.intrinsic_pixel_width;
        *draw_height = info.intrinsic_pixel_height;
    }
    double width = ceil(*draw_width * scale);
    double height = ceil(*draw_height * scale);
    if (width < 1.0 || height < 1.0 || width > UINT32_MAX || height > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint64_t revision = sulfur_svg_revision(skin->document);
    uint32_t raster_width = (uint32_t)width;
    uint32_t raster_height = (uint32_t)height;
    if (skin->texture != NULL && skin->raster_width == raster_width &&
        skin->raster_height == raster_height && skin->scale == scale &&
        skin->revision == revision) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_svg_raster_options options = {
        .width = raster_width, .height = raster_height,
        .element_id = skin->element_id,
        .element_mode = SULFUR_SVG_ELEMENT_LAYER,
        .stretch = skin->sizing == SULFUR_UI_SKIN_STRETCH,
    };
    sulfur_graphics_texture *texture = NULL;
    status = sulfur_graphics_texture_create_from_svg_options(
        context->config.graphics, skin->document, &options, &texture);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (skin->texture != NULL) {
        status = sulfur_graphics_texture_destroy(skin->texture);
        if (status != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_graphics_texture_destroy(texture);
            return status;
        }
    }
    skin->texture = texture;
    skin->raster_width = raster_width;
    skin->raster_height = raster_height;
    skin->scale = scale;
    skin->revision = revision;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status draw_nine_slice(sulfur_ui_context *context,
    sulfur_ui_skin *skin, sulfur_ui_rect bounds, sulfur_graphics_target *target,
    sulfur_graphics_color tint, double scale)
{
    double source_width = skin->raster_width / scale;
    double source_height = skin->raster_height / scale;
    sulfur_ui_insets insets = skin->nine_slice;
    if (insets.left + insets.right > source_width ||
        insets.top + insets.bottom > source_height) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    double left = fmin(insets.left, bounds.width * 0.5);
    double right = fmin(insets.right, bounds.width - left);
    double top = fmin(insets.top, bounds.height * 0.5);
    double bottom = fmin(insets.bottom, bounds.height - top);
    double xs[] = {bounds.x, bounds.x + left,
                   bounds.x + bounds.width - right, bounds.x + bounds.width};
    double ys[] = {bounds.y, bounds.y + top,
                   bounds.y + bounds.height - bottom, bounds.y + bounds.height};
    uint32_t source_left = (uint32_t)lround(insets.left * scale);
    uint32_t source_right = (uint32_t)lround(insets.right * scale);
    uint32_t source_top = (uint32_t)lround(insets.top * scale);
    uint32_t source_bottom = (uint32_t)lround(insets.bottom * scale);
    if ((uint64_t)source_left + source_right > skin->raster_width ||
        (uint64_t)source_top + source_bottom > skin->raster_height) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t sx[] = {0U, source_left,
        skin->raster_width - source_right, skin->raster_width};
    uint32_t sy[] = {0U, source_top,
        skin->raster_height - source_bottom, skin->raster_height};
    for (size_t row = 0U; row < 3U; ++row) {
        for (size_t column = 0U; column < 3U; ++column) {
            sulfur_graphics_image_region region = {
                .x = sx[column], .y = sy[row],
                .width = sx[column + 1U] - sx[column],
                .height = sy[row + 1U] - sy[row],
            };
            if (region.width == 0U || region.height == 0U) continue;
            sulfur_status status = draw_texture(context, target,
                skin->texture, &region, SULFUR_GRAPHICS_FILTER_LINEAR,
                xs[column], ys[row], xs[column + 1U] - xs[column],
                ys[row + 1U] - ys[row], tint);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_skin_draw(sulfur_ui_context *context,
    sulfur_ui_skin *skin, sulfur_ui_rect bounds, sulfur_graphics_target *target,
    double scale, sulfur_graphics_color tint)
{
    double width = 0.0;
    double height = 0.0;
    sulfur_status status = ensure_skin_texture(context, skin, bounds, scale,
        &width, &height);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (skin->sizing == SULFUR_UI_SKIN_NINE_SLICE) {
        return draw_nine_slice(context, skin, bounds, target, tint, scale);
    }
    double x = bounds.x + (bounds.width - width) * 0.5;
    double y = bounds.y + (bounds.height - height) * 0.5;
    sulfur_graphics_image_region crop = {0U, 0U,
        skin->raster_width, skin->raster_height};
    const sulfur_graphics_image_region *region = NULL;
    if (skin->sizing == SULFUR_UI_SKIN_COVER) {
        double factor_x = bounds.width / width;
        double factor_y = bounds.height / height;
        crop.width = (uint32_t)lround(skin->raster_width * factor_x);
        crop.height = (uint32_t)lround(skin->raster_height * factor_y);
        crop.width = crop.width == 0U ? 1U : crop.width;
        crop.height = crop.height == 0U ? 1U : crop.height;
        crop.x = (skin->raster_width - crop.width) / 2U;
        crop.y = (skin->raster_height - crop.height) / 2U;
        x = bounds.x;
        y = bounds.y;
        width = bounds.width;
        height = bounds.height;
        region = &crop;
    }
    return draw_texture(context, target, skin->texture,
        region, SULFUR_GRAPHICS_FILTER_LINEAR, x, y, width, height, tint);
}

static sulfur_status ensure_icon_texture(sulfur_ui_button *button, double scale,
    sulfur_graphics_texture **texture, sulfur_graphics_image_region *region)
{
    *texture = button->image_texture;
    *region = button->image_region;
    if (button->icon_svg == NULL && button->image_data == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    double width_pixels = ceil(button->image_width * scale);
    double height_pixels = ceil(button->image_height * scale);
    if (width_pixels < 1.0 || height_pixels < 1.0 ||
        width_pixels > UINT32_MAX || height_pixels > UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t width = (uint32_t)width_pixels;
    uint32_t height = (uint32_t)height_pixels;
    uint64_t revision = sulfur_svg_revision(button->icon_svg);
    if (button->cached_icon != NULL && button->cached_icon_width == width &&
        button->cached_icon_height == height && button->cached_icon_revision == revision) {
        *texture = button->cached_icon;
        *region = (sulfur_graphics_image_region){0U, 0U, width, height};
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_image *raster = NULL;
    const sulfur_image *source = button->image_data;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (button->icon_svg != NULL) {
        sulfur_graphics_texture *created = NULL;
        status = sulfur_graphics_texture_create_from_svg(
            button->control.context->config.graphics, button->icon_svg,
            width, height, &created);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (button->cached_icon != NULL) {
            status = sulfur_graphics_texture_destroy(button->cached_icon);
            if (status != SULFUR_STATUS_SUCCESS) {
                (void)sulfur_graphics_texture_destroy(created);
                return status;
            }
        }
        button->cached_icon = created;
        button->cached_icon_width = width;
        button->cached_icon_height = height;
        button->cached_icon_revision = revision;
        *texture = created;
        *region = (sulfur_graphics_image_region){0U, 0U, width, height};
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_image_info info = {0};
    const uint8_t *pixels = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_image_get_info(source, &info);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_image_get_pixels(source, &pixels);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_image_destroy(raster);
        return status;
    }
    sulfur_graphics_texture *created = NULL;
    status = sulfur_graphics_texture_create(button->control.context->config.graphics,
        info.width, info.height, pixels, &created);
    sulfur_image_destroy(raster);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (button->cached_icon != NULL) {
        status = sulfur_graphics_texture_destroy(button->cached_icon);
        if (status != SULFUR_STATUS_SUCCESS) {
            (void)sulfur_graphics_texture_destroy(created);
            return status;
        }
    }
    button->cached_icon = created;
    button->cached_icon_width = width;
    button->cached_icon_height = height;
    button->cached_icon_revision = revision;
    *texture = created;
    *region = (sulfur_graphics_image_region){0U, 0U, info.width, info.height};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_ui_button_draw_content(sulfur_ui_button *button,
    sulfur_ui_rect bounds, sulfur_graphics_target *target, double scale,
    const sulfur_ui_style_values *values)
{
    bool has_text = button->text != NULL && button->text[0] != '\0' &&
        button->content_layout != SULFUR_UI_CONTENT_IMAGE_ONLY;
    bool has_image = button->image_width > 0.0 && button->image_height > 0.0 &&
        button->content_layout != SULFUR_UI_CONTENT_TEXT_ONLY;
    if (!has_text && !has_image) return SULFUR_STATUS_SUCCESS;
    sulfur_ui_context *context = button->control.context;
    float text_width = 0.0f;
    if (has_text) {
        sulfur_status status = values->font == NULL
            ? sulfur_graphics_text_measure(context->config.graphics,
                button->text, (float)values->font_size, &text_width)
            : sulfur_graphics_font_measure(values->font, button->text,
                (float)values->font_size, &text_width);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    double text_height = has_text ? values->font_size * 1.3 : 0.0;
    bool vertical = button->content_layout == SULFUR_UI_CONTENT_IMAGE_ABOVE_TEXT ||
                    button->content_layout == SULFUR_UI_CONTENT_IMAGE_BELOW_TEXT;
    double gap = has_text && has_image ? values->gap : 0.0;
    double group_width = vertical
        ? fmax(text_width, button->image_width)
        : text_width + (has_image ? button->image_width : 0.0) + gap;
    double group_height = vertical
        ? text_height + (has_image ? button->image_height : 0.0) + gap
        : fmax(text_height, has_image ? button->image_height : 0.0);
    double inner_x = bounds.x + values->padding_x + button->control.padding.left;
    double inner_y = bounds.y + values->padding_y + button->control.padding.top;
    double inner_width = fmax(0.0, bounds.width - 2.0 * values->padding_x -
        button->control.padding.left - button->control.padding.right);
    double inner_height = fmax(0.0, bounds.height - 2.0 * values->padding_y -
        button->control.padding.top - button->control.padding.bottom);
    double group_x = inner_x + (inner_width - group_width) *
        (button->horizontal_alignment == SULFUR_UI_ALIGN_START ? 0.0 :
         button->horizontal_alignment == SULFUR_UI_ALIGN_END ? 1.0 : 0.5);
    double group_y = inner_y + (inner_height - group_height) *
        (button->vertical_alignment == SULFUR_UI_ALIGN_START ? 0.0 :
         button->vertical_alignment == SULFUR_UI_ALIGN_END ? 1.0 : 0.5);
    double image_x = group_x;
    double image_y = group_y + (group_height - button->image_height) * 0.5;
    double text_x = group_x;
    double text_y = group_y + (group_height - text_height) * 0.5;
    if (vertical) {
        image_x = group_x + (group_width - button->image_width) * 0.5;
        text_x = group_x + (group_width - text_width) * 0.5;
        if (button->content_layout == SULFUR_UI_CONTENT_IMAGE_ABOVE_TEXT) {
            image_y = group_y;
            text_y = group_y + button->image_height + gap;
        } else {
            text_y = group_y;
            image_y = group_y + text_height + gap;
        }
    } else if (has_image && has_text) {
        if (button->content_layout == SULFUR_UI_CONTENT_IMAGE_AFTER_TEXT) {
            image_x = group_x + text_width + gap;
        } else {
            text_x = group_x + button->image_width + gap;
        }
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (has_image) {
        sulfur_graphics_texture *texture = NULL;
        sulfur_graphics_image_region region = {0};
        status = ensure_icon_texture(button, scale, &texture, &region);
        if (status == SULFUR_STATUS_SUCCESS && texture != NULL) {
            sulfur_graphics_color tint = values->image_tint;
            tint.alpha *= (float)values->opacity;
            status = draw_texture(context, target, texture, &region,
                SULFUR_GRAPHICS_FILTER_LINEAR, image_x, image_y,
                button->image_width, button->image_height, tint);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && has_text) {
        sulfur_graphics_color color = values->text;
        color.alpha *= (float)values->opacity;
        float baseline = sulfur_graphics_text_baseline(context->config.graphics,
            (float)text_y, (float)text_height, (float)values->font_size);
        float max_width = (float)fmax(0.0, inner_x + inner_width - text_x);
        status = values->font == NULL
            ? sulfur_graphics_draw_text(target, button->text, (float)text_x,
                baseline, (float)values->font_size, max_width, color)
            : sulfur_graphics_draw_font_text(target, values->font, button->text,
                (float)text_x, baseline, (float)values->font_size, max_width,
                SULFUR_GRAPHICS_TEXT_LEFT, color);
    }
    return status;
}

sulfur_status sulfur_ui_button_render(sulfur_ui_button *button,
    sulfur_graphics_target *target, double scale)
{
    sulfur_ui_button_state state = {0};
    (void)sulfur_ui_button_get_state(button, &state);
    sulfur_ui_style_values values = {0};
    sulfur_ui_style_resolve(button->control.context->theme,
        &button->style, &state, &values);
    sulfur_ui_rect bounds = button->control.bounds;
    if (bounds.width <= 0.0 || bounds.height <= 0.0) return SULFUR_STATUS_SUCCESS;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    sulfur_ui_skin *skin = sulfur_ui_skin_active(button, button->skins);
    if (skin == NULL) {
        sulfur_graphics_color border = values.border;
        sulfur_graphics_color background = values.background;
        border.alpha *= (float)values.opacity;
        background.alpha *= (float)values.opacity;
        float radius = (float)fmin(values.radius,
            fmin(bounds.width, bounds.height) * 0.5);
        status = sulfur_graphics_fill_rounded_rect(target, (float)bounds.x,
            (float)bounds.y, (float)bounds.width, (float)bounds.height,
            radius, border);
        if (status == SULFUR_STATUS_SUCCESS && bounds.width > 2.0 &&
            bounds.height > 2.0) {
            status = sulfur_graphics_fill_rounded_rect(target,
                (float)(bounds.x + 1.0), (float)(bounds.y + 1.0),
                (float)(bounds.width - 2.0), (float)(bounds.height - 2.0),
                fmaxf(0.0f, radius - 1.0f), background);
        }
    } else {
        status = sulfur_ui_skin_draw(button->control.context, skin, bounds, target, scale,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, (float)values.opacity});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_draw_content(button, bounds, target, scale, &values);
    }
    sulfur_ui_skin *overlay = sulfur_ui_skin_active(button, button->overlays);
    if (status == SULFUR_STATUS_SUCCESS && overlay != NULL) {
        status = sulfur_ui_skin_draw(button->control.context, overlay, bounds, target, scale,
            (sulfur_graphics_color){1.0f, 1.0f, 1.0f, (float)values.opacity});
    }
    if (status == SULFUR_STATUS_SUCCESS && state.focus_visible) {
        sulfur_ui_skin *focus_overlay = &button->overlays[SULFUR_UI_VISUAL_FOCUS];
        if (focus_overlay->document != NULL) {
            status = sulfur_ui_skin_draw(button->control.context, focus_overlay,
                bounds, target, scale,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && state.focus_visible) {
        sulfur_ui_skin *focus = &button->skins[SULFUR_UI_VISUAL_FOCUS];
        if (focus->document != NULL) {
            status = sulfur_ui_skin_draw(button->control.context, focus,
                bounds, target, scale,
                (sulfur_graphics_color){1.0f, 1.0f, 1.0f, 1.0f});
        } else {
            status = sulfur_graphics_stroke_rect(target,
                (float)(bounds.x - values.focus_width),
                (float)(bounds.y - values.focus_width),
                (float)(bounds.width + 2.0 * values.focus_width),
                (float)(bounds.height + 2.0 * values.focus_width),
                (float)values.focus_width, values.focus);
        }
    }
    return status;
}
