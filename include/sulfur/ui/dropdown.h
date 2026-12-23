#ifndef SULFUR_UI_DROPDOWN_H
#define SULFUR_UI_DROPDOWN_H

#include <sulfur/ui/control.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_context sulfur_ui_context;
typedef struct sulfur_ui_dropdown sulfur_ui_dropdown;

typedef enum sulfur_ui_dropdown_kind {
    SULFUR_UI_DROPDOWN_MENU,
    SULFUR_UI_DROPDOWN_SELECT,
    SULFUR_UI_DROPDOWN_TYPEAHEAD,
} sulfur_ui_dropdown_kind;

enum {
    SULFUR_UI_DROPDOWN_ITEM_DISABLED = 1U << 0,
    SULFUR_UI_DROPDOWN_ITEM_SEPARATOR = 1U << 1,
    SULFUR_UI_DROPDOWN_ITEM_CHECKED = 1U << 2,
    SULFUR_UI_DROPDOWN_ITEM_KEEP_OPEN = 1U << 3,
};

typedef struct sulfur_ui_dropdown_item {
    uint64_t id;
    uint64_t parent_id;
    uint64_t value;
    const char *label;
    const char *shortcut;
    const sulfur_svg *icon;
    unsigned flags;
} sulfur_ui_dropdown_item;

typedef struct sulfur_ui_dropdown_choice {
    uint64_t item_id;
    uint64_t value;
    const char *label;
    bool custom;
} sulfur_ui_dropdown_choice;

typedef struct sulfur_ui_dropdown_accessibility {
    sulfur_ui_accessibility control;
    bool has_popup;
    bool expanded;
    bool editable;
    const char *value_text;
    const char *shortcut;
    bool checkable;
    bool checked;
} sulfur_ui_dropdown_accessibility;

typedef enum sulfur_ui_dropdown_event_kind {
    SULFUR_UI_DROPDOWN_ACTION,
    SULFUR_UI_DROPDOWN_SELECTION_CHANGED,
    SULFUR_UI_DROPDOWN_REQUEST_ITEMS,
} sulfur_ui_dropdown_event_kind;

typedef struct sulfur_ui_dropdown_event {
    uint64_t context_id;
    uint64_t control_id;
    sulfur_ui_dropdown_event_kind kind;
    sulfur_ui_activation_source source;
    uint64_t monotonic_ns;
    sulfur_ui_dropdown_choice previous;
    sulfur_ui_dropdown_choice choice;
    uint64_t request_id;
    const char *query;
} sulfur_ui_dropdown_event;

extern const sulfur_event_type sulfur_ui_dropdown_event_type;

typedef bool (*sulfur_ui_dropdown_filter_function)(const sulfur_ui_dropdown_item *item,
    const char *query, void *user);

sulfur_status sulfur_ui_dropdown_create(sulfur_ui_context *context, sulfur_ui_dropdown_kind kind,
    const char *label, sulfur_ui_dropdown **dropdown);
void sulfur_ui_dropdown_destroy(sulfur_ui_dropdown *dropdown);
sulfur_ui_control *sulfur_ui_dropdown_control(sulfur_ui_dropdown *dropdown);
sulfur_ui_control *sulfur_ui_dropdown_item_control(sulfur_ui_dropdown *dropdown, uint64_t id);
sulfur_status sulfur_ui_dropdown_get_accessibility(const sulfur_ui_dropdown *dropdown, uint64_t item_id,
    sulfur_ui_dropdown_accessibility *accessibility);
sulfur_status sulfur_ui_dropdown_set_items(sulfur_ui_dropdown *dropdown,
    const sulfur_ui_dropdown_item *items, size_t count);
sulfur_status sulfur_ui_dropdown_set_item_checked(sulfur_ui_dropdown *dropdown, uint64_t id, bool checked);
sulfur_status sulfur_ui_dropdown_open(sulfur_ui_dropdown *dropdown);
sulfur_status sulfur_ui_dropdown_close(sulfur_ui_dropdown *dropdown);
bool sulfur_ui_dropdown_is_open(const sulfur_ui_dropdown *dropdown);
sulfur_status sulfur_ui_dropdown_get_popup_bounds(const sulfur_ui_dropdown *dropdown, sulfur_ui_rect *bounds);
sulfur_status sulfur_ui_dropdown_set_popup_height(sulfur_ui_dropdown *dropdown, double max_height);
sulfur_status sulfur_ui_dropdown_set_popup_svg(sulfur_ui_dropdown *dropdown,
    const sulfur_svg *document, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_dropdown_set_item_style(sulfur_ui_dropdown *dropdown, const sulfur_ui_style *style);

sulfur_status sulfur_ui_dropdown_set_allow_empty(sulfur_ui_dropdown *dropdown, bool allow);
sulfur_status sulfur_ui_dropdown_select(sulfur_ui_dropdown *dropdown, uint64_t id, bool notify);
sulfur_status sulfur_ui_dropdown_get_selection(const sulfur_ui_dropdown *dropdown, sulfur_ui_dropdown_choice *choice);
sulfur_status sulfur_ui_dropdown_set_allow_custom(sulfur_ui_dropdown *dropdown, bool allow);
sulfur_status sulfur_ui_dropdown_set_filter(sulfur_ui_dropdown *dropdown, sulfur_ui_dropdown_filter_function filter,
    void *user);
sulfur_status sulfur_ui_dropdown_set_query(sulfur_ui_dropdown *dropdown, const char *query);
const char *sulfur_ui_dropdown_get_query(const sulfur_ui_dropdown *dropdown);
sulfur_status sulfur_ui_dropdown_set_async(sulfur_ui_dropdown *dropdown, bool enabled);
sulfur_status sulfur_ui_dropdown_supply(sulfur_ui_dropdown *dropdown, uint64_t request_id,
    const sulfur_ui_dropdown_item *items, size_t count);

#ifdef __cplusplus
}
#endif

#endif
