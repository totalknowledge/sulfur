#ifndef SULFUR_UI_SLIDER_H
#define SULFUR_UI_SLIDER_H

#include <sulfur/ui/button.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_slider sulfur_ui_slider;

typedef enum sulfur_ui_slider_orientation {
    SULFUR_UI_SLIDER_HORIZONTAL,
    SULFUR_UI_SLIDER_VERTICAL,
} sulfur_ui_slider_orientation;

typedef enum sulfur_ui_slider_update_mode {
    SULFUR_UI_SLIDER_LIVE,
    SULFUR_UI_SLIDER_COMMIT_ON_RELEASE,
} sulfur_ui_slider_update_mode;

typedef enum sulfur_ui_slider_track_click {
    SULFUR_UI_SLIDER_TRACK_JUMP,
    SULFUR_UI_SLIDER_TRACK_PAGE,
} sulfur_ui_slider_track_click;

typedef enum sulfur_ui_slider_layer {
    SULFUR_UI_SLIDER_BACKGROUND,
    SULFUR_UI_SLIDER_TRACK,
    SULFUR_UI_SLIDER_FILLED_TRACK,
    SULFUR_UI_SLIDER_HANDLE,
    SULFUR_UI_SLIDER_TICK,
    SULFUR_UI_SLIDER_FOREGROUND,
    SULFUR_UI_SLIDER_FOCUS_INDICATOR,
    SULFUR_UI_SLIDER_LAYER_COUNT,
} sulfur_ui_slider_layer;

typedef enum sulfur_ui_slider_event_kind {
    SULFUR_UI_SLIDER_DRAG_STARTED,
    SULFUR_UI_SLIDER_PREVIEW_CHANGED,
    SULFUR_UI_SLIDER_VALUE_CHANGED,
    SULFUR_UI_SLIDER_DRAG_COMPLETED,
    SULFUR_UI_SLIDER_DRAG_CANCELLED,
    SULFUR_UI_SLIDER_VALUE_COMMITTED,
} sulfur_ui_slider_event_kind;

typedef struct sulfur_ui_slider_event {
    uint64_t context_id;
    uint64_t control_id;
    sulfur_ui_slider_event_kind kind;
    double previous;
    double value;
    sulfur_ui_activation_source source;
    uint64_t monotonic_ns;
} sulfur_ui_slider_event;

extern const sulfur_event_type sulfur_ui_slider_event_type;

sulfur_status sulfur_ui_slider_create(sulfur_ui_context *context,
                                       sulfur_ui_slider **slider);
void sulfur_ui_slider_destroy(sulfur_ui_slider *slider);
sulfur_ui_control *sulfur_ui_slider_control(sulfur_ui_slider *slider);
sulfur_status sulfur_ui_slider_get_value(const sulfur_ui_slider *slider,
                                         double *value);
sulfur_status sulfur_ui_slider_get_preview(const sulfur_ui_slider *slider,
                                           double *value);
sulfur_status sulfur_ui_slider_set_value(sulfur_ui_slider *slider,
                                         double value, bool notify);
sulfur_status sulfur_ui_slider_get_range(const sulfur_ui_slider *slider,
                                         double *minimum, double *maximum);
sulfur_status sulfur_ui_slider_set_range(sulfur_ui_slider *slider,
                                         double minimum, double maximum);
sulfur_status sulfur_ui_slider_get_step(const sulfur_ui_slider *slider,
                                        double *step);
sulfur_status sulfur_ui_slider_set_step(sulfur_ui_slider *slider, double step);
sulfur_status sulfur_ui_slider_set_orientation(sulfur_ui_slider *slider,
    sulfur_ui_slider_orientation orientation);
sulfur_status sulfur_ui_slider_set_reversed(sulfur_ui_slider *slider,
                                            bool reversed);
sulfur_status sulfur_ui_slider_set_keyboard_increment(sulfur_ui_slider *slider,
                                                       double increment);
sulfur_status sulfur_ui_slider_set_page_increment(sulfur_ui_slider *slider,
                                                   double increment);
sulfur_status sulfur_ui_slider_set_wheel_increment(sulfur_ui_slider *slider,
                                                    double increment);
sulfur_status sulfur_ui_slider_set_update_mode(sulfur_ui_slider *slider,
    sulfur_ui_slider_update_mode mode);
sulfur_status sulfur_ui_slider_set_track_click(sulfur_ui_slider *slider,
    sulfur_ui_slider_track_click behavior);
sulfur_status sulfur_ui_slider_set_style(sulfur_ui_slider *slider,
                                         const sulfur_ui_style *style);
sulfur_status sulfur_ui_slider_set_geometry(sulfur_ui_slider *slider,
    double track_thickness, double handle_width, double handle_height);
/* A parsed SVG is borrowed. Pass NULL to clear the selected layer and state. */
sulfur_status sulfur_ui_slider_set_skin_svg(sulfur_ui_slider *slider,
    sulfur_ui_slider_layer layer, sulfur_ui_visual_state state, const sulfur_svg *document,
    const char *element_id, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_slider_set_skin_memory(sulfur_ui_slider *slider,
    sulfur_ui_slider_layer layer, sulfur_ui_visual_state state, const void *data, size_t byte_count,
    const char *element_id, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_slider_set_skin_file(sulfur_ui_slider *slider,
    sulfur_ui_slider_layer layer, sulfur_ui_visual_state state, const char *path,
    const char *element_id, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice);
/* Uniform ticks span the numeric range, including both endpoints. Zero hides ticks. */
sulfur_status sulfur_ui_slider_set_ticks(sulfur_ui_slider *slider, uint32_t count, bool labels);
sulfur_status sulfur_ui_slider_set_value_display(sulfur_ui_slider *slider, bool visible);
sulfur_status sulfur_ui_slider_measure(const sulfur_ui_slider *slider,
                                       double *width, double *height);

#ifdef __cplusplus
}
#endif

#endif
