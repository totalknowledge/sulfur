#ifndef SULFUR_UI_COLLECTION_H
#define SULFUR_UI_COLLECTION_H

#include <sulfur/ui/control.h>
#include <sulfur/event.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_collection sulfur_ui_collection;

typedef enum sulfur_ui_collection_activation {
    SULFUR_UI_COLLECTION_ENTER,
    SULFUR_UI_COLLECTION_SINGLE_CLICK,
    SULFUR_UI_COLLECTION_DOUBLE_CLICK,
} sulfur_ui_collection_activation;

enum {
    SULFUR_UI_ITEM_DISABLED = 1U << 0,
    SULFUR_UI_ITEM_BRANCH = 1U << 1,
    SULFUR_UI_ITEM_LAZY = 1U << 2,
    SULFUR_UI_ITEM_CHECKBOX = 1U << 3,
    SULFUR_UI_ITEM_CHECKED = 1U << 4,
};

typedef struct sulfur_ui_collection_item {
    uint64_t id, parent_id, value;
    void *user_data;
    const char *text;
    const sulfur_svg *icon;
    sulfur_graphics_texture *image;
    sulfur_graphics_image_region region;
    sulfur_pane *content;
    double extent;
    uint32_t flags;
} sulfur_ui_collection_item;

typedef enum sulfur_ui_collection_event_kind {
    SULFUR_UI_COLLECTION_SELECTION_CHANGED,
    SULFUR_UI_COLLECTION_ACTIVATED,
    SULFUR_UI_COLLECTION_REORDERED,
    SULFUR_UI_COLLECTION_EXPANDED,
    SULFUR_UI_COLLECTION_COLLAPSED,
    SULFUR_UI_COLLECTION_REQUEST_CHILDREN,
    SULFUR_UI_COLLECTION_CHECK_CHANGED,
} sulfur_ui_collection_event_kind;

typedef struct sulfur_ui_collection_event {
    uint64_t context_id, control_id, item_id, parent_id, value;
    sulfur_ui_collection_event_kind kind;
    sulfur_ui_activation_source source;
    bool selected, checked;
} sulfur_ui_collection_event;

extern const sulfur_event_type sulfur_ui_collection_event_type;

typedef bool (*sulfur_ui_collection_filter_fn)(const sulfur_ui_collection_item *item, void *user);
typedef int (*sulfur_ui_collection_compare_fn)(const sulfur_ui_collection_item *left,
    const sulfur_ui_collection_item *right, void *user);
typedef sulfur_status (*sulfur_ui_collection_model_fn)(size_t index, sulfur_ui_collection_item *item, void *user);
typedef sulfur_status (*sulfur_ui_collection_render_fn)(const sulfur_ui_collection_item *item,
    sulfur_graphics_target *target, sulfur_ui_rect bounds, double scale, void *user);

typedef struct sulfur_ui_collection_config {
    bool tree, horizontal, multiple, allow_empty, alternating, separators, connectors, drag_reorder;
    double item_extent, spacing, indentation;
    sulfur_ui_collection_activation activation;
    const char *empty_text;
    const sulfur_svg *branch_icon, *leaf_icon;
    sulfur_ui_collection_render_fn render_item;
    void *render_user;
} sulfur_ui_collection_config;

typedef struct sulfur_ui_collection_accessibility {
    sulfur_ui_role role;
    uint64_t id, parent_id;
    const char *name;
    size_t level, position, visible_count;
    bool enabled, selected, expanded, expandable, focused;
} sulfur_ui_collection_accessibility;

sulfur_status sulfur_ui_collection_create(sulfur_ui_context *context,
    const sulfur_ui_collection_config *config, sulfur_ui_collection **collection);
void sulfur_ui_collection_destroy(sulfur_ui_collection *collection);
sulfur_ui_control *sulfur_ui_collection_control(sulfur_ui_collection *collection);
sulfur_status sulfur_ui_collection_set_model(sulfur_ui_collection *collection, size_t count,
    sulfur_ui_collection_model_fn model, void *user);
sulfur_status sulfur_ui_collection_insert(sulfur_ui_collection *collection, const sulfur_ui_collection_item *item);
sulfur_status sulfur_ui_collection_update(sulfur_ui_collection *collection, const sulfur_ui_collection_item *item);
sulfur_status sulfur_ui_collection_remove(sulfur_ui_collection *collection, uint64_t id);
sulfur_status sulfur_ui_collection_move(sulfur_ui_collection *collection, uint64_t id, uint64_t parent_id, uint64_t before_id);
sulfur_status sulfur_ui_collection_set_view(sulfur_ui_collection *collection, sulfur_ui_collection_filter_fn filter,
    sulfur_ui_collection_compare_fn compare, void *user);
sulfur_status sulfur_ui_collection_select(sulfur_ui_collection *collection, uint64_t id, bool selected);
bool sulfur_ui_collection_is_selected(const sulfur_ui_collection *collection, uint64_t id);
sulfur_status sulfur_ui_collection_expand(sulfur_ui_collection *collection, uint64_t id, bool expanded);
sulfur_status sulfur_ui_collection_expand_all(sulfur_ui_collection *collection, bool expanded);
sulfur_status sulfur_ui_collection_scroll_to(sulfur_ui_collection *collection, uint64_t id);
size_t sulfur_ui_collection_visible_count(sulfur_ui_collection *collection);
sulfur_status sulfur_ui_collection_get_accessibility(sulfur_ui_collection *collection, uint64_t id,
    sulfur_ui_collection_accessibility *accessibility);

#ifdef __cplusplus
}
#endif

#endif
