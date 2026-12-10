#ifndef SULFUR_UI_STYLE_H
#define SULFUR_UI_STYLE_H

#include <sulfur/graphics.h>

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum sulfur_ui_style_variant {
    SULFUR_UI_STYLE_STANDARD,
    SULFUR_UI_STYLE_SUGGESTED,
    SULFUR_UI_STYLE_DESTRUCTIVE,
    SULFUR_UI_STYLE_FLAT,
    SULFUR_UI_STYLE_PILL,
    SULFUR_UI_STYLE_CIRCULAR,
} sulfur_ui_style_variant;

typedef enum sulfur_ui_visual_state {
    SULFUR_UI_VISUAL_NORMAL,
    SULFUR_UI_VISUAL_SELECTED,
    SULFUR_UI_VISUAL_HOVERED,
    SULFUR_UI_VISUAL_PRESSED,
    SULFUR_UI_VISUAL_DISABLED,
    SULFUR_UI_VISUAL_SELECTED_HOVERED,
    SULFUR_UI_VISUAL_SELECTED_PRESSED,
    SULFUR_UI_VISUAL_FOCUS,
    SULFUR_UI_VISUAL_STATE_COUNT,
} sulfur_ui_visual_state;

enum {
    SULFUR_UI_STYLE_BACKGROUND = 1U << 0,
    SULFUR_UI_STYLE_BORDER = 1U << 1,
    SULFUR_UI_STYLE_TEXT = 1U << 2,
    SULFUR_UI_STYLE_IMAGE_TINT = 1U << 3,
    SULFUR_UI_STYLE_FOCUS = 1U << 4,
    SULFUR_UI_STYLE_RADIUS = 1U << 5,
    SULFUR_UI_STYLE_OPACITY = 1U << 6,
    SULFUR_UI_STYLE_FONT_SIZE = 1U << 7,
    SULFUR_UI_STYLE_PADDING = 1U << 8,
    SULFUR_UI_STYLE_GAP = 1U << 9,
    SULFUR_UI_STYLE_MIN_SIZE = 1U << 10,
    SULFUR_UI_STYLE_FOCUS_WIDTH = 1U << 11,
    SULFUR_UI_STYLE_FONT = 1U << 12,
    SULFUR_UI_STYLE_TEXT_SHADOW = 1U << 13,
};

typedef struct sulfur_ui_style_values {
    sulfur_graphics_color background;
    sulfur_graphics_color border;
    sulfur_graphics_color text;
    sulfur_graphics_color image_tint;
    sulfur_graphics_color focus;
    double radius;
    double opacity;
    double font_size;
    double padding_x;
    double padding_y;
    double gap;
    double min_width;
    double min_height;
    double focus_width;
    sulfur_graphics_font *font;
    sulfur_graphics_text_shadow text_shadow;
} sulfur_ui_style_values;

typedef struct sulfur_ui_style_override {
    uint32_t fields;
    sulfur_ui_style_values values;
} sulfur_ui_style_override;

typedef struct sulfur_ui_style {
    sulfur_ui_style_variant variant;
    sulfur_ui_style_override states[SULFUR_UI_VISUAL_STATE_COUNT];
} sulfur_ui_style;

void sulfur_ui_style_init(sulfur_ui_style *style,
                          sulfur_ui_style_variant variant);

#ifdef __cplusplus
}
#endif

#endif
