#include "ui/ui_internal.h"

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
}

static sulfur_graphics_color color(float red, float green, float blue, float alpha)
{
    return (sulfur_graphics_color){red, green, blue, alpha};
}

void sulfur_ui_style_resolve(sulfur_ui_theme theme,
    const sulfur_ui_style *style, const sulfur_ui_button_state *state,
    sulfur_ui_style_values *values)
{
    bool dark = theme == SULFUR_UI_THEME_DARK;
    *values = (sulfur_ui_style_values){
        .background = dark ? color(0.22f, 0.23f, 0.25f, 1.0f)
                           : color(0.96f, 0.96f, 0.97f, 1.0f),
        .border = dark ? color(0.13f, 0.14f, 0.16f, 1.0f)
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
        values->text = color(1.0f, 1.0f, 1.0f, 1.0f);
        break;
    case SULFUR_UI_STYLE_DESTRUCTIVE:
        values->background = color(0.78f, 0.18f, 0.20f, 1.0f);
        values->border = color(0.61f, 0.12f, 0.15f, 1.0f);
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
        values->background = dark ? color(0.24f, 0.42f, 0.65f, 1.0f)
                                  : color(0.70f, 0.83f, 0.98f, 1.0f);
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
