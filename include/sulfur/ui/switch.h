#ifndef SULFUR_UI_SWITCH_H
#define SULFUR_UI_SWITCH_H

#include <sulfur/ui/control.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_context sulfur_ui_context;
typedef struct sulfur_ui_switch sulfur_ui_switch;

typedef struct sulfur_ui_switch_geometry {
    double track_width;
    double track_height;
    double track_radius;
    double track_border_width;
    double thumb_width;
    double thumb_height;
    double thumb_radius;
    double thumb_spacing;
    double gap;
} sulfur_ui_switch_geometry;

typedef struct sulfur_ui_switch_event {
    uint64_t context_id;
    uint64_t control_id;
    bool previous;
    bool value;
    sulfur_ui_activation_source source;
    uint64_t monotonic_ns;
} sulfur_ui_switch_event;

extern const sulfur_event_type sulfur_ui_switch_event_type;

sulfur_status sulfur_ui_switch_create(sulfur_ui_context *context, sulfur_ui_switch **control);
void sulfur_ui_switch_destroy(sulfur_ui_switch *control);
sulfur_ui_control *sulfur_ui_switch_control(sulfur_ui_switch *control);
bool sulfur_ui_switch_get_value(const sulfur_ui_switch *control);
sulfur_status sulfur_ui_switch_set_value(sulfur_ui_switch *control, bool value, bool notify);
sulfur_status sulfur_ui_switch_toggle(sulfur_ui_switch *control);
sulfur_status sulfur_ui_switch_set_geometry(sulfur_ui_switch *control, const sulfur_ui_switch_geometry *geometry);
sulfur_status sulfur_ui_switch_set_track_text(sulfur_ui_switch *control, const char *off, const char *on);
sulfur_status sulfur_ui_switch_set_transition_duration(sulfur_ui_switch *control, uint64_t duration_nanoseconds);

#ifdef __cplusplus
}
#endif

#endif
