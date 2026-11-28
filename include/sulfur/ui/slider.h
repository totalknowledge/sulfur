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
sulfur_status sulfur_ui_slider_measure(const sulfur_ui_slider *slider,
                                       double *width, double *height);

#ifdef __cplusplus
}
#endif

#endif
