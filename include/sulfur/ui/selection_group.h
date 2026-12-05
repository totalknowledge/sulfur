#ifndef SULFUR_UI_SELECTION_GROUP_H
#define SULFUR_UI_SELECTION_GROUP_H

#include <sulfur/ui/control.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_context sulfur_ui_context;
typedef struct sulfur_ui_selection_group sulfur_ui_selection_group;

typedef enum sulfur_ui_selection_policy {
    SULFUR_UI_SELECTION_REQUIRED,
    SULFUR_UI_SELECTION_OPTIONAL,
} sulfur_ui_selection_policy;

typedef enum sulfur_ui_selection_arrows {
    SULFUR_UI_SELECTION_ARROWS_NONE,
    SULFUR_UI_SELECTION_ARROWS_HORIZONTAL,
    SULFUR_UI_SELECTION_ARROWS_VERTICAL,
    SULFUR_UI_SELECTION_ARROWS_BOTH,
} sulfur_ui_selection_arrows;

typedef struct sulfur_ui_selection_event {
    uint64_t context_id;
    uint64_t group_id;
    uint64_t previous_member_id;
    uint64_t selected_member_id;
    sulfur_ui_activation_source source;
    uint64_t monotonic_ns;
} sulfur_ui_selection_event;

extern const sulfur_event_type sulfur_ui_selection_event_type;

sulfur_status sulfur_ui_selection_group_create(sulfur_ui_context *context,
    sulfur_ui_selection_group **group);
void sulfur_ui_selection_group_destroy(sulfur_ui_selection_group *group);
uint64_t sulfur_ui_selection_group_id(const sulfur_ui_selection_group *group);
sulfur_status sulfur_ui_selection_group_add(sulfur_ui_selection_group *group,
    sulfur_ui_control *member);
sulfur_status sulfur_ui_selection_group_remove(sulfur_ui_selection_group *group,
    uint64_t member_id);
size_t sulfur_ui_selection_group_count(const sulfur_ui_selection_group *group);
sulfur_status sulfur_ui_selection_group_member(const sulfur_ui_selection_group *group,
    size_t index, uint64_t *member_id);
uint64_t sulfur_ui_selection_group_selected(const sulfur_ui_selection_group *group);
sulfur_status sulfur_ui_selection_group_select(sulfur_ui_selection_group *group,
    uint64_t member_id, bool notify);
sulfur_status sulfur_ui_selection_group_clear(sulfur_ui_selection_group *group, bool notify);
sulfur_status sulfur_ui_selection_group_set_policy(sulfur_ui_selection_group *group,
    sulfur_ui_selection_policy policy);
sulfur_status sulfur_ui_selection_group_set_navigation(sulfur_ui_selection_group *group,
    sulfur_ui_selection_arrows arrows, bool wrap);

#ifdef __cplusplus
}
#endif

#endif
