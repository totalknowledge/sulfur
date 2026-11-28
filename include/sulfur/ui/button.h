#ifndef SULFUR_UI_BUTTON_H
#define SULFUR_UI_BUTTON_H

#include <sulfur/format/svg.h>
#include <sulfur/ui/control.h>
#include <sulfur/ui/style.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_context sulfur_ui_context;
typedef struct sulfur_ui_button sulfur_ui_button;

typedef enum sulfur_ui_content_layout {
    SULFUR_UI_CONTENT_TEXT_ONLY,
    SULFUR_UI_CONTENT_IMAGE_ONLY,
    SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT,
    SULFUR_UI_CONTENT_IMAGE_AFTER_TEXT,
    SULFUR_UI_CONTENT_IMAGE_ABOVE_TEXT,
    SULFUR_UI_CONTENT_IMAGE_BELOW_TEXT,
} sulfur_ui_content_layout;

typedef enum sulfur_ui_alignment {
    SULFUR_UI_ALIGN_START,
    SULFUR_UI_ALIGN_CENTER,
    SULFUR_UI_ALIGN_END,
} sulfur_ui_alignment;

typedef enum sulfur_ui_skin_sizing {
    SULFUR_UI_SKIN_STRETCH,
    SULFUR_UI_SKIN_CONTAIN,
    SULFUR_UI_SKIN_COVER,
    SULFUR_UI_SKIN_NATURAL,
    SULFUR_UI_SKIN_NINE_SLICE,
} sulfur_ui_skin_sizing;

typedef struct sulfur_ui_button_state {
    bool hovered;
    bool pressed;
    bool armed;
    bool focused;
    bool focus_visible;
    bool enabled;
    bool visible;
    bool selected;
    bool default_action;
} sulfur_ui_button_state;

sulfur_status sulfur_ui_button_create(sulfur_ui_context *context,
                                       sulfur_ui_button **button);
void sulfur_ui_button_destroy(sulfur_ui_button *button);
sulfur_ui_control *sulfur_ui_button_control(sulfur_ui_button *button);
sulfur_status sulfur_ui_button_set_text(sulfur_ui_button *button, const char *text);
sulfur_status sulfur_ui_button_set_image(sulfur_ui_button *button,
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    double width, double height);
sulfur_status sulfur_ui_button_set_image_data(sulfur_ui_button *button,
                                               const sulfur_image *image);
sulfur_status sulfur_ui_button_set_svg_icon(sulfur_ui_button *button,
    const sulfur_svg *document, double width, double height);
sulfur_status sulfur_ui_button_set_content_layout(sulfur_ui_button *button,
                                                    sulfur_ui_content_layout layout);
sulfur_status sulfur_ui_button_set_alignment(sulfur_ui_button *button,
    sulfur_ui_alignment horizontal, sulfur_ui_alignment vertical);
sulfur_status sulfur_ui_button_set_style(sulfur_ui_button *button,
                                          const sulfur_ui_style *style);
sulfur_status sulfur_ui_button_set_enabled(sulfur_ui_button *button, bool enabled);
sulfur_status sulfur_ui_button_set_visible(sulfur_ui_button *button, bool visible);
sulfur_status sulfur_ui_button_set_bounds(sulfur_ui_button *button,
                                           sulfur_ui_rect bounds);
sulfur_status sulfur_ui_button_set_toggle(sulfur_ui_button *button, bool toggle);
sulfur_status sulfur_ui_button_set_repeat(sulfur_ui_button *button,
    uint64_t delay_ns, uint64_t interval_ns);
sulfur_status sulfur_ui_button_set_selected(sulfur_ui_button *button, bool selected);
sulfur_status sulfur_ui_button_set_default(sulfur_ui_button *button,
                                            bool default_action);
sulfur_status sulfur_ui_button_get_state(const sulfur_ui_button *button,
                                          sulfur_ui_button_state *state);
sulfur_status sulfur_ui_button_measure(const sulfur_ui_button *button,
                                        double *width, double *height);
sulfur_status sulfur_ui_button_activate(sulfur_ui_button *button);
sulfur_status sulfur_ui_button_set_skin_svg(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const sulfur_svg *document,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_button_set_skin_memory(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const void *data, size_t byte_count,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_button_set_skin_file(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const char *path, const char *element_id,
    sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_button_set_overlay_svg(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const sulfur_svg *document,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_button_set_overlay_memory(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const void *data, size_t byte_count,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_button_set_overlay_file(sulfur_ui_button *button,
    sulfur_ui_visual_state state, const char *path, const char *element_id,
    sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_button_invalidate_skin(sulfur_ui_button *button);

#ifdef __cplusplus
}
#endif

#endif
