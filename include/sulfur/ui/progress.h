#ifndef SULFUR_UI_PROGRESS_H
#define SULFUR_UI_PROGRESS_H

#include <sulfur/ui/control.h>
#include <sulfur/event.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_progress sulfur_ui_progress;

typedef enum sulfur_ui_progress_mode {
    SULFUR_UI_PROGRESS_DETERMINATE,
    SULFUR_UI_PROGRESS_INDETERMINATE,
    SULFUR_UI_PROGRESS_SPINNER,
} sulfur_ui_progress_mode;

typedef enum sulfur_ui_progress_state {
    SULFUR_UI_PROGRESS_NORMAL,
    SULFUR_UI_PROGRESS_ACTIVE,
    SULFUR_UI_PROGRESS_PAUSED,
    SULFUR_UI_PROGRESS_COMPLETED,
    SULFUR_UI_PROGRESS_WARNING,
    SULFUR_UI_PROGRESS_ERROR,
} sulfur_ui_progress_state;

typedef enum sulfur_ui_progress_label {
    SULFUR_UI_PROGRESS_TEXT,
    SULFUR_UI_PROGRESS_PERCENT,
    SULFUR_UI_PROGRESS_NUMBER,
} sulfur_ui_progress_label;

typedef struct sulfur_ui_progress_configuration {
    sulfur_ui_progress_mode mode;
    sulfur_ui_progress_state state;
    sulfur_ui_progress_label label;
    double minimum, maximum, value, thickness;
    uint64_t transition_ns, period_ns;
    bool vertical, reversed, running;
} sulfur_ui_progress_configuration;

typedef struct sulfur_ui_progress_event {
    uint64_t context_id, control_id;
    sulfur_ui_progress_mode mode;
    sulfur_ui_progress_state state;
    double minimum, maximum, value;
    bool running;
} sulfur_ui_progress_event;

extern const sulfur_event_type sulfur_ui_progress_event_type;

sulfur_status sulfur_ui_progress_create(sulfur_ui_context *context, sulfur_ui_progress **progress);
void sulfur_ui_progress_destroy(sulfur_ui_progress *progress);
sulfur_ui_control *sulfur_ui_progress_control(sulfur_ui_progress *progress);
sulfur_status sulfur_ui_progress_configure(sulfur_ui_progress *progress, const sulfur_ui_progress_configuration *config);
sulfur_status sulfur_ui_progress_set_value(sulfur_ui_progress *progress, double value);
sulfur_status sulfur_ui_progress_get_configuration(const sulfur_ui_progress *progress, sulfur_ui_progress_configuration *config);
bool sulfur_ui_progress_is_indeterminate(const sulfur_ui_progress *progress);

#ifdef __cplusplus
}
#endif

#endif
