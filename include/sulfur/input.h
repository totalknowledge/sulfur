#ifndef SULFUR_INPUT_H
#define SULFUR_INPUT_H

#include <sulfur/event.h>
#include <sulfur/clipboard.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_input_context sulfur_input_context;
typedef uint64_t sulfur_input_device_id;
typedef uint64_t sulfur_input_text_session_id;

typedef enum sulfur_input_backend {
    SULFUR_INPUT_BACKEND_APPLICATION = 1,
    SULFUR_INPUT_BACKEND_WAYLAND,
    SULFUR_INPUT_BACKEND_EVDEV,
    SULFUR_INPUT_BACKEND_WIN32,
} sulfur_input_backend;

typedef enum sulfur_input_connection {
    SULFUR_INPUT_CONNECTION_UNKNOWN,
    SULFUR_INPUT_CONNECTION_USB,
    SULFUR_INPUT_CONNECTION_BLUETOOTH,
    SULFUR_INPUT_CONNECTION_WIRELESS,
    SULFUR_INPUT_CONNECTION_INTERNAL,
    SULFUR_INPUT_CONNECTION_VIRTUAL,
} sulfur_input_connection;

typedef enum sulfur_input_classification {
    SULFUR_INPUT_CLASS_UNKNOWN,
    SULFUR_INPUT_CLASS_KEYBOARD,
    SULFUR_INPUT_CLASS_POINTER,
    SULFUR_INPUT_CLASS_TOUCH,
    SULFUR_INPUT_CLASS_TABLET,
    SULFUR_INPUT_CLASS_CONTROLLER,
    SULFUR_INPUT_CLASS_ACCESSIBILITY,
    SULFUR_INPUT_CLASS_OTHER,
} sulfur_input_classification;

enum {
    SULFUR_INPUT_FEEDBACK_RUMBLE = 1U,
    SULFUR_INPUT_FEEDBACK_FORCE = 2U,
    SULFUR_INPUT_FEEDBACK_LED = 4U,
};

typedef enum sulfur_input_control_kind {
    SULFUR_INPUT_CONTROL_KEY,
    SULFUR_INPUT_CONTROL_BUTTON,
    SULFUR_INPUT_CONTROL_ABSOLUTE_AXIS,
    SULFUR_INPUT_CONTROL_RELATIVE_AXIS,
    SULFUR_INPUT_CONTROL_TRIGGER,
    SULFUR_INPUT_CONTROL_SWITCH,
    SULFUR_INPUT_CONTROL_HAT,
    SULFUR_INPUT_CONTROL_CONTACT,
    SULFUR_INPUT_CONTROL_PRESSURE,
    SULFUR_INPUT_CONTROL_TILT,
    SULFUR_INPUT_CONTROL_ROTATION,
    SULFUR_INPUT_CONTROL_DISTANCE,
    SULFUR_INPUT_CONTROL_PROXIMITY,
    SULFUR_INPUT_CONTROL_NATIVE,
} sulfur_input_control_kind;

typedef struct sulfur_input_control {
    sulfur_input_control_kind kind;
    uint32_t native_type;
    uint32_t native_code;
    uint32_t meaning;
    double minimum;
    double maximum;
} sulfur_input_control;

typedef struct sulfur_input_device_information {
    sulfur_input_device_id id;
    sulfur_input_backend backend;
    sulfur_input_connection connection;
    sulfur_input_classification classification;
    const char *name;
    const char *manufacturer;
    const char *persistent_id;
    uint32_t vendor_id;
    uint32_t product_id;
    uint64_t seat_id;
    uint32_t feedback_capabilities;
    bool physical_device;
    bool virtual_device;
    bool logical_source;
    size_t control_count;
} sulfur_input_device_information;

typedef enum sulfur_input_event_kind {
    SULFUR_INPUT_DEVICE_CONNECTED,
    SULFUR_INPUT_DEVICE_DISCONNECTED,
    SULFUR_INPUT_CAPABILITIES_CHANGED,
    SULFUR_INPUT_KEY_PRESSED,
    SULFUR_INPUT_KEY_RELEASED,
    SULFUR_INPUT_KEY_REPEATED,
    SULFUR_INPUT_BUTTON_PRESSED,
    SULFUR_INPUT_BUTTON_RELEASED,
    SULFUR_INPUT_ABSOLUTE_CHANGED,
    SULFUR_INPUT_RELATIVE_CHANGED,
    SULFUR_INPUT_POINTER_MOVED,
    SULFUR_INPUT_SCROLLED,
    SULFUR_INPUT_CONTACT_BEGAN,
    SULFUR_INPUT_CONTACT_MOVED,
    SULFUR_INPUT_CONTACT_ENDED,
    SULFUR_INPUT_CONTACT_CANCELLED,
    SULFUR_INPUT_GESTURE_BEGAN,
    SULFUR_INPUT_GESTURE_UPDATED,
    SULFUR_INPUT_GESTURE_ENDED,
    SULFUR_INPUT_TEXT_PREEDIT,
    SULFUR_INPUT_TEXT_COMMITTED,
    SULFUR_INPUT_SWITCH_CHANGED,
    SULFUR_INPUT_FOCUS_CHANGED,
    SULFUR_INPUT_FEEDBACK_STATUS,
    SULFUR_INPUT_STATE_SYNCHRONIZED,
    SULFUR_INPUT_EVENTS_LOST,
    SULFUR_INPUT_NATIVE,
    SULFUR_INPUT_POINTER_ENTERED,
    SULFUR_INPUT_POINTER_LEFT,
    SULFUR_INPUT_MODIFIERS_CHANGED,
} sulfur_input_event_kind;

enum {
    SULFUR_INPUT_MOD_SHIFT = 1U << 0,
    SULFUR_INPUT_MOD_CONTROL = 1U << 1,
    SULFUR_INPUT_MOD_ALT = 1U << 2,
    SULFUR_INPUT_MOD_SUPER = 1U << 3,
    SULFUR_INPUT_MOD_CAPS_LOCK = 1U << 4,
    SULFUR_INPUT_MOD_NUM_LOCK = 1U << 5,
};

typedef struct sulfur_input_event {
    sulfur_input_event_kind kind;
    sulfur_input_device_id device_id;
    uint64_t sequence;
    uint64_t monotonic_ns;
    uint64_t native_timestamp;
    uint64_t window_id;
    uint64_t contact_id;
    size_t control_index;
    double value;
    double x;
    double y;
    bool focused;
    uint64_t lost_count;
    sulfur_input_text_session_id text_session_id;
    const char *text;
    size_t preedit_caret;
    size_t preedit_selection_start;
    size_t preedit_selection_end;
    size_t delete_before;
    size_t delete_after;
    bool text_transaction;
    const void *native_data;
    size_t native_size;
    uint32_t modifiers;
} sulfur_input_event;

typedef struct sulfur_input_diagnostics {
    uint64_t dropped_events;
    uint64_t synchronization_events;
    uint64_t retry_failures;
    sulfur_status last_retry_status;
    size_t unsynchronized_devices;
} sulfur_input_diagnostics;

typedef struct sulfur_input_contact {
    uint64_t id;
    double x;
    double y;
} sulfur_input_contact;

extern const sulfur_event_type sulfur_input_event_type;

sulfur_status sulfur_input_context_create(sulfur_input_context **context);
void sulfur_input_context_destroy(sulfur_input_context *context);
sulfur_status sulfur_input_attach_event_loop(sulfur_input_context *context,
                                             sulfur_event_loop *loop);
sulfur_status sulfur_input_detach_event_loop(sulfur_input_context *context);
sulfur_status sulfur_input_backend_available(sulfur_input_backend backend,
                                              bool *available);
sulfur_status sulfur_input_backend_initialize(sulfur_input_context *context,
                                               sulfur_input_backend backend);
sulfur_status sulfur_input_device_register(sulfur_input_context *context,
    const sulfur_input_device_information *info, const sulfur_input_control *controls,
    size_t control_count, sulfur_input_device_id *device_id);
sulfur_status sulfur_input_device_remove(sulfur_input_context *context,
                                         sulfur_input_device_id device_id);
sulfur_status sulfur_input_device_count(const sulfur_input_context *context,
                                        size_t *count);
sulfur_status sulfur_input_device_at(const sulfur_input_context *context,
                                     size_t index, sulfur_input_device_information *info);
sulfur_status sulfur_input_device_get(const sulfur_input_context *context,
    sulfur_input_device_id device_id, sulfur_input_device_information *info);
sulfur_status sulfur_input_control_get(const sulfur_input_context *context,
    sulfur_input_device_id device_id, size_t index, sulfur_input_control *control);
sulfur_status sulfur_input_state_get(const sulfur_input_context *context,
    sulfur_input_device_id device_id, size_t index, double *value);
sulfur_status sulfur_input_focus_get(const sulfur_input_context *context,
    sulfur_input_device_id device_id, bool *focused);
sulfur_status sulfur_input_contact_count(const sulfur_input_context *context,
    sulfur_input_device_id device_id, size_t *count);
sulfur_status sulfur_input_contact_at(const sulfur_input_context *context,
    sulfur_input_device_id device_id, size_t index, sulfur_input_contact *contact);
sulfur_status sulfur_input_publish(sulfur_input_context *context,
                                    const sulfur_input_event *event);
sulfur_status sulfur_input_text_inject(sulfur_input_context *context,
    uint64_t window_id, sulfur_input_text_session_id session_id,
    sulfur_input_device_id device_id, sulfur_input_event_kind kind,
    const char *text, size_t preedit_caret,
    size_t preedit_selection_start, size_t preedit_selection_end,
    size_t delete_before, size_t delete_after, bool transaction);
sulfur_status sulfur_input_get_diagnostics(const sulfur_input_context *context,
                                            sulfur_input_diagnostics *diagnostics);

typedef struct sulfur_input_captured_key {
    size_t control;
    sulfur_input_device_id device;
    char text[5];
    bool held;
} sulfur_input_captured_key;

bool sulfur_input_key_text_event(sulfur_input_captured_key *keys, size_t count, const sulfur_input_event *event,
    char text[5], bool *any_held);
sulfur_status sulfur_input_edit_text(char *text, size_t capacity, size_t *length,
    size_t delete_before, const char *insert, bool *changed);

typedef enum sulfur_input_text_purpose {
    SULFUR_INPUT_TEXT_PURPOSE_GENERAL,
    SULFUR_INPUT_TEXT_PURPOSE_MULTILINE,
    SULFUR_INPUT_TEXT_PURPOSE_NUMBER,
    SULFUR_INPUT_TEXT_PURPOSE_DECIMAL,
    SULFUR_INPUT_TEXT_PURPOSE_TELEPHONE,
    SULFUR_INPUT_TEXT_PURPOSE_EMAIL,
    SULFUR_INPUT_TEXT_PURPOSE_URL,
    SULFUR_INPUT_TEXT_PURPOSE_PASSWORD,
    SULFUR_INPUT_TEXT_PURPOSE_PIN,
    SULFUR_INPUT_TEXT_PURPOSE_SEARCH,
} sulfur_input_text_purpose;

enum {
    SULFUR_INPUT_TEXT_HINT_AUTOCORRECT = 1U << 0,
    SULFUR_INPUT_TEXT_HINT_SPELLCHECK = 1U << 1,
    SULFUR_INPUT_TEXT_HINT_CAPITALIZATION = 1U << 2,
    SULFUR_INPUT_TEXT_HINT_COMPLETION = 1U << 3,
    SULFUR_INPUT_TEXT_HINT_SENSITIVE = 1U << 4,
    SULFUR_INPUT_TEXT_HINT_HIDDEN_TEXT = 1U << 5,
};

typedef struct sulfur_input_text_rect {
    double x;
    double y;
    double width;
    double height;
} sulfur_input_text_rect;

typedef struct sulfur_input_text_configuration {
    sulfur_input_text_purpose purpose;
    uint32_t hints;
    const char *surrounding_text;
    size_t caret_offset;
    size_t selection_anchor_offset;
    sulfur_input_text_rect caret_rect;
    bool allow_surrounding_text;
} sulfur_input_text_configuration;

sulfur_status sulfur_input_text_session_start(sulfur_input_context *context,
    uint64_t window_id, const sulfur_input_text_configuration *config,
    sulfur_input_text_session_id *session_id);
sulfur_status sulfur_input_text_session_update(sulfur_input_context *context,
    sulfur_input_text_session_id session_id,
    const sulfur_input_text_configuration *config);
sulfur_status sulfur_input_text_session_stop(sulfur_input_context *context,
                                               sulfur_input_text_session_id session_id);
sulfur_status sulfur_input_text_session_cancel(sulfur_input_context *context,
                                                sulfur_input_text_session_id session_id);
sulfur_status sulfur_input_text_session_get_active(
    const sulfur_input_context *context, uint64_t window_id,
    sulfur_input_text_session_id *session_id);
sulfur_status sulfur_input_text_session_get_configuration(
    const sulfur_input_context *context,
    sulfur_input_text_session_id session_id,
    sulfur_input_text_configuration *config);
sulfur_status sulfur_input_text_session_available(
    const sulfur_input_context *context, uint64_t window_id,
    bool *available);

#ifdef __cplusplus
}
#endif

#endif
