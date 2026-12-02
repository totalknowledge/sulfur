#ifndef SULFUR_UI_CONTROL_H
#define SULFUR_UI_CONTROL_H

#include <sulfur/graphics.h>
#include <sulfur/window.h>
#include <sulfur/input.h>
#include <sulfur/format/svg.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_control sulfur_ui_control;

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

typedef enum sulfur_ui_activation_source {
    SULFUR_UI_SOURCE_POINTER,
    SULFUR_UI_SOURCE_TOUCH,
    SULFUR_UI_SOURCE_KEYBOARD,
    SULFUR_UI_SOURCE_CONTROLLER,
    SULFUR_UI_SOURCE_PROGRAMMATIC,
} sulfur_ui_activation_source;

typedef struct sulfur_ui_rect {
    double x;
    double y;
    double width;
    double height;
} sulfur_ui_rect;

typedef sulfur_layout_insets sulfur_ui_insets;

typedef enum sulfur_ui_role {
    SULFUR_UI_ROLE_BUTTON,
    SULFUR_UI_ROLE_CHECKBOX,
    SULFUR_UI_ROLE_SLIDER,
    SULFUR_UI_ROLE_GENERIC,
} sulfur_ui_role;

typedef struct sulfur_ui_accessibility {
    sulfur_ui_role role;
    const char *name;
    const char *description;
    sulfur_ui_rect bounds;
    bool enabled;
    bool visible;
    bool focused;
    bool selected;
    bool mixed;
    bool can_activate;
    bool has_numeric_value;
    double minimum_value;
    double maximum_value;
    double current_value;
    double step_size;
    bool vertical;
} sulfur_ui_accessibility;

typedef bool (*sulfur_ui_hit_callback)(const sulfur_ui_control *control,
    double local_x, double local_y, void *user);

typedef enum sulfur_ui_hit_shape {
    SULFUR_UI_HIT_RECTANGLE,
    SULFUR_UI_HIT_ROUNDED,
    SULFUR_UI_HIT_ELLIPSE,
    SULFUR_UI_HIT_SVG_ALPHA,
    SULFUR_UI_HIT_CALLBACK,
} sulfur_ui_hit_shape;

sulfur_status sulfur_pane_insert_control(sulfur_pane *pane, sulfur_ui_control *control,
    size_t position, const sulfur_layout_item *item);
sulfur_pane *sulfur_ui_control_get_pane(const sulfur_ui_control *control);
sulfur_status sulfur_ui_control_set_layout_border(sulfur_ui_control *control, sulfur_ui_insets border,
    sulfur_graphics_color color);
uint64_t sulfur_ui_control_id(const sulfur_ui_control *control);
sulfur_status sulfur_ui_control_set_bounds(sulfur_ui_control *control,
                                            sulfur_ui_rect bounds);
sulfur_status sulfur_ui_control_get_bounds(const sulfur_ui_control *control,
                                            sulfur_ui_rect *bounds);
sulfur_status sulfur_ui_control_set_size_limits(sulfur_ui_control *control,
    double min_width, double min_height, double max_width, double max_height);
sulfur_status sulfur_ui_control_set_visible(sulfur_ui_control *control, bool visible);
sulfur_status sulfur_ui_control_set_enabled(sulfur_ui_control *control, bool enabled);
sulfur_status sulfur_ui_control_set_focusable(sulfur_ui_control *control,
                                               bool focusable);
sulfur_status sulfur_ui_control_set_stacking(sulfur_ui_control *control,
                                              int32_t stacking);
sulfur_status sulfur_ui_control_set_navigation_order(sulfur_ui_control *control, int32_t order);
sulfur_status sulfur_ui_control_set_hit_testable(sulfur_ui_control *control, bool hit_testable);
sulfur_status sulfur_ui_control_set_accepts_input(sulfur_ui_control *control, bool accepts_input);
sulfur_status sulfur_ui_control_measure(const sulfur_ui_control *control, double *width, double *height);
sulfur_status sulfur_ui_control_set_padding(sulfur_ui_control *control,
                                             sulfur_ui_insets padding);
sulfur_status sulfur_ui_control_set_margin(sulfur_ui_control *control,
                                            sulfur_ui_insets margin);
sulfur_status sulfur_ui_control_set_accessibility(sulfur_ui_control *control,
    const char *name, const char *description);
sulfur_status sulfur_ui_control_get_accessibility(const sulfur_ui_control *control,
                                                   sulfur_ui_accessibility *info);
sulfur_status sulfur_ui_control_set_user_data(sulfur_ui_control *control,
                                               void *user_data);
void *sulfur_ui_control_user_data(const sulfur_ui_control *control);
sulfur_status sulfur_ui_control_set_hit_shape(sulfur_ui_control *control,
    sulfur_ui_hit_shape shape, double radius);
sulfur_status sulfur_ui_control_set_hit_callback(sulfur_ui_control *control,
    sulfur_ui_hit_callback callback, void *user);
/* The borrowed SVG is rasterized at the current scale. Hits require Graphics. */
sulfur_status sulfur_ui_control_set_hit_svg(sulfur_ui_control *control,
    const sulfur_svg *document, const char *element_id, uint8_t alpha_threshold);

#ifdef __cplusplus
}
#endif

#endif
