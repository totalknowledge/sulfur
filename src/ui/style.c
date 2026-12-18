#include "ui/ui_internal.h"

#include <math.h>

#include <string.h>

void sulfur_ui_style_init(sulfur_ui_style *style,
                          sulfur_ui_style_variant variant)
{
    if (style == NULL) {
        return;
    }
    memset(style, 0, sizeof(*style));
    style->variant = variant;
}

static void apply(sulfur_ui_style_values *base,
                  const sulfur_ui_style_override *override)
{
    uint32_t fields = override->fields;
    const sulfur_ui_style_values *values = &override->values;
    if (fields & SULFUR_UI_STYLE_BACKGROUND) base->background = values->background;
    if (fields & SULFUR_UI_STYLE_BORDER) base->border = values->border;
    if (fields & SULFUR_UI_STYLE_TEXT) base->text = values->text;
    if (fields & SULFUR_UI_STYLE_IMAGE_TINT) base->image_tint = values->image_tint;
    if (fields & SULFUR_UI_STYLE_FOCUS) base->focus = values->focus;
    if (fields & SULFUR_UI_STYLE_RADIUS) base->radius = values->radius;
    if (fields & SULFUR_UI_STYLE_OPACITY) base->opacity = values->opacity;
    if (fields & SULFUR_UI_STYLE_FONT_SIZE) base->font_size = values->font_size;
    if (fields & SULFUR_UI_STYLE_PADDING) {
        base->padding_x = values->padding_x;
        base->padding_y = values->padding_y;
    }
    if (fields & SULFUR_UI_STYLE_GAP) base->gap = values->gap;
    if (fields & SULFUR_UI_STYLE_MIN_SIZE) {
        base->min_width = values->min_width;
        base->min_height = values->min_height;
    }
    if (fields & SULFUR_UI_STYLE_FOCUS_WIDTH) base->focus_width = values->focus_width;
    if (fields & SULFUR_UI_STYLE_FONT) base->font = values->font;
    if (fields & SULFUR_UI_STYLE_TEXT_SHADOW) base->text_shadow = values->text_shadow;
}

static sulfur_graphics_color color(float red, float green, float blue, float alpha)
{
    return (sulfur_graphics_color){red, green, blue, alpha};
}

void sulfur_ui_style_resolve(sulfur_ui_theme theme,
    const sulfur_ui_style *style, const sulfur_ui_visual *state,
    sulfur_ui_style_values *values)
{
    bool dark = theme == SULFUR_UI_THEME_DARK;
    *values = (sulfur_ui_style_values){
        .background = dark ? color(0.22f, 0.23f, 0.25f, 1.0f)
                           : color(0.96f, 0.96f, 0.97f, 1.0f),
        .border = dark ? color(0.32f, 0.33f, 0.36f, 1.0f)
                       : color(0.76f, 0.78f, 0.80f, 1.0f),
        .text = dark ? color(0.96f, 0.96f, 0.97f, 1.0f)
                     : color(0.12f, 0.13f, 0.15f, 1.0f),
        .image_tint = color(1.0f, 1.0f, 1.0f, 1.0f),
        .focus = color(0.20f, 0.52f, 0.92f, 1.0f),
        .radius = 6.0,
        .opacity = 1.0,
        .font_size = 14.0,
        .padding_x = 12.0,
        .padding_y = 6.0,
        .gap = 6.0,
        .min_width = 34.0,
        .min_height = 34.0,
        .focus_width = 2.0,
    };
    switch (style->variant) {
    case SULFUR_UI_STYLE_SUGGESTED:
        values->background = color(0.19f, 0.45f, 0.83f, 1.0f);
        values->border = color(0.12f, 0.35f, 0.72f, 1.0f);
        values->focus = color(1.0f, 1.0f, 1.0f, 0.9f);
        values->text = color(1.0f, 1.0f, 1.0f, 1.0f);
        break;
    case SULFUR_UI_STYLE_DESTRUCTIVE:
        values->background = color(0.78f, 0.18f, 0.20f, 1.0f);
        values->border = color(0.61f, 0.12f, 0.15f, 1.0f);
        values->focus = color(1.0f, 1.0f, 1.0f, 0.9f);
        values->text = color(1.0f, 1.0f, 1.0f, 1.0f);
        break;
    case SULFUR_UI_STYLE_FLAT:
        values->background.alpha = 0.0f;
        values->border.alpha = 0.0f;
        break;
    case SULFUR_UI_STYLE_PILL:
    case SULFUR_UI_STYLE_CIRCULAR:
        values->radius = 10000.0;
        break;
    case SULFUR_UI_STYLE_STANDARD:
    default:
        break;
    }
    apply(values, &style->states[SULFUR_UI_VISUAL_NORMAL]);
    if (state->selected) {
        values->background = dark ? color(0.13f, 0.27f, 0.47f, 1.0f)
                                  : color(0.56f, 0.71f, 0.92f, 1.0f);
        apply(values, &style->states[SULFUR_UI_VISUAL_SELECTED]);
    }
    if (state->pressed) {
        values->background.red *= 0.78f;
        values->background.green *= 0.78f;
        values->background.blue *= 0.78f;
        apply(values, &style->states[SULFUR_UI_VISUAL_PRESSED]);
        if (state->selected) {
            apply(values, &style->states[SULFUR_UI_VISUAL_SELECTED_PRESSED]);
        }
    } else if (state->hovered) {
        values->background.red += (1.0f - values->background.red) * 0.08f;
        values->background.green += (1.0f - values->background.green) * 0.08f;
        values->background.blue += (1.0f - values->background.blue) * 0.08f;
        apply(values, &style->states[SULFUR_UI_VISUAL_HOVERED]);
        if (state->selected) {
            apply(values, &style->states[SULFUR_UI_VISUAL_SELECTED_HOVERED]);
        }
    }
    if (!state->enabled) {
        values->opacity *= 0.48;
        apply(values, &style->states[SULFUR_UI_VISUAL_DISABLED]);
    }
    if (state->focus_visible) {
        apply(values, &style->states[SULFUR_UI_VISUAL_FOCUS]);
    }
}

sulfur_status sulfur_ui_style_set(sulfur_ui_control *control,
    sulfur_ui_style *destination, const sulfur_ui_style *style)
{
    if (style == NULL ||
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
        SULFUR_UI_STYLE_FOCUS_WIDTH | SULFUR_UI_STYLE_FONT | SULFUR_UI_STYLE_TEXT_SHADOW;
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
                (!isfinite(values->focus_width) || values->focus_width < 0.0)) ||
            ((fields & SULFUR_UI_STYLE_TEXT_SHADOW) &&
                (!isfinite(values->text_shadow.offset_x) || !isfinite(values->text_shadow.offset_y) ||
                 !isfinite(values->text_shadow.blur) || values->text_shadow.blur < 0.0f ||
                 !(values->text_shadow.color.red >= 0.0f && values->text_shadow.color.red <= 1.0f) ||
                 !(values->text_shadow.color.green >= 0.0f && values->text_shadow.color.green <= 1.0f) ||
                 !(values->text_shadow.color.blue >= 0.0f && values->text_shadow.color.blue <= 1.0f) ||
                 !(values->text_shadow.color.alpha >= 0.0f && values->text_shadow.color.alpha <= 1.0f)))) {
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
    *destination = *style;
    sulfur_ui_control_invalidate(control);
    return SULFUR_STATUS_SUCCESS;
}
