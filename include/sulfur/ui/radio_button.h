#ifndef SULFUR_UI_RADIO_BUTTON_H
#define SULFUR_UI_RADIO_BUTTON_H

#include <sulfur/ui/selection_group.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_radio_button sulfur_ui_radio_button;

sulfur_status sulfur_ui_radio_button_create(sulfur_ui_context *context, sulfur_ui_radio_button **radio);
void sulfur_ui_radio_button_destroy(sulfur_ui_radio_button *radio);
sulfur_ui_control *sulfur_ui_radio_button_control(sulfur_ui_radio_button *radio);
sulfur_status sulfur_ui_radio_button_set_group(sulfur_ui_radio_button *radio, sulfur_ui_selection_group *group);
sulfur_ui_selection_group *sulfur_ui_radio_button_get_group(const sulfur_ui_radio_button *radio);
bool sulfur_ui_radio_button_is_selected(const sulfur_ui_radio_button *radio);
sulfur_status sulfur_ui_radio_button_set_selected(sulfur_ui_radio_button *radio, bool selected, bool notify);
sulfur_status sulfur_ui_radio_button_set_indicator_geometry(sulfur_ui_radio_button *radio,
    double diameter, double border_width, double mark_diameter, double gap);

#ifdef __cplusplus
}
#endif

#endif
