#ifndef SULFUR_UI_CHECKBOX_H
#define SULFUR_UI_CHECKBOX_H

#include <sulfur/ui/button.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_checkbox sulfur_ui_checkbox;

typedef enum sulfur_ui_checkbox_value {
    SULFUR_UI_CHECKBOX_UNCHECKED,
    SULFUR_UI_CHECKBOX_CHECKED,
    SULFUR_UI_CHECKBOX_INDETERMINATE,
} sulfur_ui_checkbox_value;

typedef enum sulfur_ui_checkbox_placement {
    SULFUR_UI_CHECKBOX_LEADING,
    SULFUR_UI_CHECKBOX_TRAILING,
    SULFUR_UI_CHECKBOX_ABOVE,
    SULFUR_UI_CHECKBOX_BELOW,
} sulfur_ui_checkbox_placement;

typedef enum sulfur_ui_checkbox_appearance {
    SULFUR_UI_CHECKBOX_NORMAL,
    SULFUR_UI_CHECKBOX_HOVERED,
    SULFUR_UI_CHECKBOX_PRESSED,
    SULFUR_UI_CHECKBOX_DISABLED,
    SULFUR_UI_CHECKBOX_FOCUS,
} sulfur_ui_checkbox_appearance;

typedef enum sulfur_ui_checkbox_layer {
    SULFUR_UI_CHECKBOX_INDICATOR,
    SULFUR_UI_CHECKBOX_MARK,
    SULFUR_UI_CHECKBOX_BACKGROUND,
    SULFUR_UI_CHECKBOX_OVERLAY,
} sulfur_ui_checkbox_layer;

typedef struct sulfur_ui_checkbox_event {
    uint64_t context_id;
    uint64_t control_id;
    sulfur_ui_checkbox_value previous;
    sulfur_ui_checkbox_value value;
    sulfur_ui_activation_source source;
    uint64_t monotonic_ns;
} sulfur_ui_checkbox_event;

extern const sulfur_event_type sulfur_ui_checkbox_event_type;

sulfur_status sulfur_ui_checkbox_create(sulfur_ui_context *context,
                                         sulfur_ui_checkbox **checkbox);
void sulfur_ui_checkbox_destroy(sulfur_ui_checkbox *checkbox);
sulfur_ui_control *sulfur_ui_checkbox_control(sulfur_ui_checkbox *checkbox);
sulfur_status sulfur_ui_checkbox_get_value(const sulfur_ui_checkbox *checkbox,
                                            sulfur_ui_checkbox_value *value);
sulfur_status sulfur_ui_checkbox_set_value(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_value value, bool notify);
sulfur_status sulfur_ui_checkbox_toggle(sulfur_ui_checkbox *checkbox);
sulfur_status sulfur_ui_checkbox_set_three_state(sulfur_ui_checkbox *checkbox,
                                                  bool enabled);
sulfur_status sulfur_ui_checkbox_set_text(sulfur_ui_checkbox *checkbox,
                                           const char *text);
sulfur_status sulfur_ui_checkbox_set_image(sulfur_ui_checkbox *checkbox,
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    double width, double height);
sulfur_status sulfur_ui_checkbox_set_image_data(sulfur_ui_checkbox *checkbox,
                                                 const sulfur_image *image);
sulfur_status sulfur_ui_checkbox_set_svg_icon(sulfur_ui_checkbox *checkbox,
    const sulfur_svg *document, double width, double height);
sulfur_status sulfur_ui_checkbox_set_content_layout(sulfur_ui_checkbox *checkbox,
                                                     sulfur_ui_content_layout layout);
sulfur_status sulfur_ui_checkbox_set_alignment(sulfur_ui_checkbox *checkbox,
    sulfur_ui_alignment horizontal, sulfur_ui_alignment vertical);
sulfur_status sulfur_ui_checkbox_set_style(sulfur_ui_checkbox *checkbox,
                                            const sulfur_ui_style *style);
sulfur_status sulfur_ui_checkbox_set_placement(sulfur_ui_checkbox *checkbox,
                                                sulfur_ui_checkbox_placement placement);
sulfur_status sulfur_ui_checkbox_set_indicator_geometry(sulfur_ui_checkbox *checkbox,
    double width, double height, double radius, double border_width,
    double gap, double mark_width);
sulfur_status sulfur_ui_checkbox_measure(const sulfur_ui_checkbox *checkbox,
                                          double *width, double *height);
sulfur_status sulfur_ui_checkbox_set_skin_svg(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_layer layer, sulfur_ui_checkbox_value value,
    sulfur_ui_checkbox_appearance appearance, const sulfur_svg *document,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_checkbox_set_skin_memory(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_layer layer, sulfur_ui_checkbox_value value,
    sulfur_ui_checkbox_appearance appearance, const void *data, size_t byte_count,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_checkbox_set_skin_file(sulfur_ui_checkbox *checkbox,
    sulfur_ui_checkbox_layer layer, sulfur_ui_checkbox_value value,
    sulfur_ui_checkbox_appearance appearance, const char *path,
    const char *element_id, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_checkbox_invalidate_skins(sulfur_ui_checkbox *checkbox);

#ifdef __cplusplus
}
#endif

#endif
