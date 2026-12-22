#ifndef SULFUR_UI_PANE_DECORATIONS_H
#define SULFUR_UI_PANE_DECORATIONS_H

#include <sulfur/ui/control.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_context sulfur_ui_context;
typedef struct sulfur_ui_tabs sulfur_ui_tabs;
typedef struct sulfur_ui_splitter sulfur_ui_splitter;
typedef struct sulfur_ui_scrollbar sulfur_ui_scrollbar;
typedef struct sulfur_ui_collapsible sulfur_ui_collapsible;
typedef struct sulfur_ui_accordion sulfur_ui_accordion;

typedef enum sulfur_ui_pane_edge {
    SULFUR_UI_PANE_TOP,
    SULFUR_UI_PANE_BOTTOM,
    SULFUR_UI_PANE_LEFT,
    SULFUR_UI_PANE_RIGHT,
} sulfur_ui_pane_edge;

typedef enum sulfur_ui_pane_event_kind {
    SULFUR_UI_TAB_SELECTED,
    SULFUR_UI_TAB_CLOSE_REQUESTED,
    SULFUR_UI_TAB_REORDERED,
    SULFUR_UI_SPLITTER_RESIZED,
    SULFUR_UI_PANE_SCROLLED,
    SULFUR_UI_PANE_EXPANDED,
    SULFUR_UI_PANE_COLLAPSED,
} sulfur_ui_pane_event_kind;

typedef struct sulfur_ui_pane_event {
    uint64_t context_id;
    uint64_t pane_id;
    uint64_t control_id;
    sulfur_ui_pane_event_kind kind;
    sulfur_ui_activation_source source;
    uint64_t monotonic_ns;
    uint64_t previous_pane_id;
    uint64_t first_pane_id;
    uint64_t second_pane_id;
    sulfur_layout_rect first_bounds;
    sulfur_layout_rect second_bounds;
    double scroll_x;
    double scroll_y;
    size_t position;
} sulfur_ui_pane_event;

extern const sulfur_event_type sulfur_ui_pane_event_type;

/* Use as tab_length to share the strip equally after subtracting the gaps.
   Zero sizes tabs to content, positive lengths are fixed. */
enum { SULFUR_UI_TAB_FILL = -1 };

typedef struct sulfur_ui_tabs_configuration {
    sulfur_ui_pane_edge edge;
    double strip_size;
    double tab_length;
    sulfur_ui_alignment alignment;
    bool drag_reorder;
} sulfur_ui_tabs_configuration;

typedef struct sulfur_ui_tab_configuration {
    const char *label;
    const sulfur_svg *icon;
    bool disabled;
    bool closable;
} sulfur_ui_tab_configuration;

sulfur_status sulfur_ui_tabs_create(sulfur_ui_context *context, sulfur_pane *pane,
    const sulfur_ui_tabs_configuration *config, sulfur_ui_tabs **tabs);
void sulfur_ui_tabs_destroy(sulfur_ui_tabs *tabs);
sulfur_status sulfur_ui_tabs_insert(sulfur_ui_tabs *tabs, sulfur_pane *child, size_t position,
    const sulfur_ui_tab_configuration *config);
sulfur_status sulfur_ui_tabs_remove(sulfur_ui_tabs *tabs, uint64_t pane_id);
sulfur_status sulfur_ui_tabs_move(sulfur_ui_tabs *tabs, uint64_t pane_id, size_t position);
sulfur_status sulfur_ui_tabs_select(sulfur_ui_tabs *tabs, uint64_t pane_id);
uint64_t sulfur_ui_tabs_selected(const sulfur_ui_tabs *tabs);
size_t sulfur_ui_tabs_count(const sulfur_ui_tabs *tabs);
sulfur_ui_control *sulfur_ui_tabs_control(const sulfur_ui_tabs *tabs, uint64_t pane_id);

typedef struct sulfur_ui_tab_information {
    uint64_t pane_id;
    sulfur_pane *pane;
    sulfur_ui_control *control;
    size_t position;
    bool selected;
    bool disabled;
    bool closable;
} sulfur_ui_tab_information;

/* Reports the tab currently at position, reflecting drag and programmatic
   reordering. The pane and control are borrowed. */
sulfur_status sulfur_ui_tabs_get_tab(const sulfur_ui_tabs *tabs, size_t position, sulfur_ui_tab_information *info);

typedef struct sulfur_ui_splitter_configuration {
    double thickness;
    double hit_size;
    double keyboard_step;
    bool preview;
    bool fixed;
    bool collapsible;
    bool resettable;
} sulfur_ui_splitter_configuration;

sulfur_status sulfur_ui_splitter_create(sulfur_ui_context *context, sulfur_pane *first, sulfur_pane *second,
    const sulfur_ui_splitter_configuration *config, sulfur_ui_splitter **splitter);
void sulfur_ui_splitter_destroy(sulfur_ui_splitter *splitter);
sulfur_ui_control *sulfur_ui_splitter_control(sulfur_ui_splitter *splitter);
sulfur_status sulfur_ui_splitter_resize(sulfur_ui_splitter *splitter, double first_size);
sulfur_status sulfur_ui_splitter_collapse(sulfur_ui_splitter *splitter, bool first);
sulfur_status sulfur_ui_splitter_restore(sulfur_ui_splitter *splitter);
sulfur_status sulfur_ui_splitter_reset(sulfur_ui_splitter *splitter);

typedef struct sulfur_ui_splitter_state {
    bool horizontal;
    double position;
    double first_size;
    double second_size;
    double ratio;
    bool collapsed;
    bool first_collapsed;
    bool second_collapsed;
    double restore_position;
    double restore_ratio;
} sulfur_ui_splitter_state;

/* position is the current extent of the first pane along the split axis.
   restore_position and restore_ratio are the split that restore returns to
   while collapsed, and the current split otherwise. */
sulfur_status sulfur_ui_splitter_get_state(sulfur_ui_splitter *splitter, sulfur_ui_splitter_state *state);

typedef enum sulfur_ui_scrollbar_visibility {
    SULFUR_UI_SCROLLBAR_AUTO,
    SULFUR_UI_SCROLLBAR_ALWAYS,
    SULFUR_UI_SCROLLBAR_HIDDEN,
} sulfur_ui_scrollbar_visibility;

typedef struct sulfur_ui_scrollbar_configuration {
    sulfur_ui_scrollbar_visibility visibility;
    double thickness;
    double minimum_thumb;
    double thumb_inset;
    double step;
    bool overlay;
    bool buttons;
} sulfur_ui_scrollbar_configuration;

sulfur_status sulfur_ui_scrollbar_create(sulfur_ui_context *context, sulfur_pane *pane,
    bool vertical, const sulfur_ui_scrollbar_configuration *config, sulfur_ui_scrollbar **scrollbar);
void sulfur_ui_scrollbar_destroy(sulfur_ui_scrollbar *scrollbar);
sulfur_status sulfur_ui_scrollbar_configure(sulfur_ui_scrollbar *scrollbar,
    const sulfur_ui_scrollbar_configuration *config);
sulfur_ui_control *sulfur_ui_scrollbar_control(sulfur_ui_scrollbar *scrollbar);
sulfur_status sulfur_ui_scrollbar_get_geometry(const sulfur_ui_scrollbar *scrollbar,
    sulfur_ui_rect *track, sulfur_ui_rect *thumb);

typedef struct sulfur_ui_collapsible_configuration {
    const char *label;
    const sulfur_svg *expanded_icon;
    const sulfur_svg *collapsed_icon;
    uint64_t transition_ns;
    bool expanded;
    bool horizontal;
    bool hide_indicator;
} sulfur_ui_collapsible_configuration;

sulfur_status sulfur_ui_collapsible_create(sulfur_ui_context *context, sulfur_pane *pane,
    sulfur_pane *header, sulfur_pane *content, const sulfur_ui_collapsible_configuration *config,
    sulfur_ui_collapsible **area);
sulfur_status sulfur_ui_card_make_collapsible(sulfur_ui_context *context, sulfur_pane *card,
    sulfur_pane *header, sulfur_pane *body, sulfur_pane *footer, const sulfur_ui_collapsible_configuration *config,
    sulfur_ui_collapsible **area);
void sulfur_ui_collapsible_destroy(sulfur_ui_collapsible *area);
bool sulfur_ui_collapsible_is_expanded(const sulfur_ui_collapsible *area);
sulfur_status sulfur_ui_collapsible_set_expanded(sulfur_ui_collapsible *area, bool expanded);
sulfur_ui_control *sulfur_ui_collapsible_control(sulfur_ui_collapsible *area);

typedef enum sulfur_ui_accordion_policy {
    SULFUR_UI_ACCORDION_INDEPENDENT,
    SULFUR_UI_ACCORDION_MULTIPLE,
    SULFUR_UI_ACCORDION_EXCLUSIVE,
    SULFUR_UI_ACCORDION_REQUIRED_EXCLUSIVE,
} sulfur_ui_accordion_policy;

sulfur_status sulfur_ui_accordion_create(sulfur_ui_context *context, sulfur_pane *pane,
    bool horizontal, sulfur_ui_accordion_policy policy, sulfur_ui_accordion **accordion);
void sulfur_ui_accordion_destroy(sulfur_ui_accordion *accordion);
sulfur_status sulfur_ui_accordion_add(sulfur_ui_accordion *accordion, sulfur_ui_collapsible *area);
sulfur_status sulfur_ui_accordion_remove(sulfur_ui_accordion *accordion, sulfur_ui_collapsible *area);

#ifdef __cplusplus
}
#endif

#endif
