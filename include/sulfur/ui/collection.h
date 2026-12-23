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

typedef bool (*sulfur_ui_collection_filter_function)(const sulfur_ui_collection_item *item, void *user);
typedef int (*sulfur_ui_collection_compare_function)(const sulfur_ui_collection_item *left,
    const sulfur_ui_collection_item *right, void *user);
typedef sulfur_status (*sulfur_ui_collection_model_function)(size_t index, sulfur_ui_collection_item *item, void *user);
typedef sulfur_status (*sulfur_ui_collection_render_function)(const sulfur_ui_collection_item *item,
    sulfur_graphics_target *target, sulfur_ui_rect bounds, double scale, void *user);

typedef struct sulfur_ui_collection_configuration {
    bool tree, horizontal, multiple, allow_empty, alternating, separators, connectors, drag_reorder;
    double item_extent, spacing, indentation;
    sulfur_ui_collection_activation activation;
    const char *empty_text;
    const sulfur_svg *branch_icon, *leaf_icon;
    sulfur_ui_collection_render_function render_item;
    void *render_user;
} sulfur_ui_collection_configuration;

typedef struct sulfur_ui_collection_accessibility {
    sulfur_ui_role role;
    uint64_t id, parent_id;
    const char *name;
    size_t level, position, visible_count;
    bool enabled, selected, expanded, expandable, focused;
} sulfur_ui_collection_accessibility;

sulfur_status sulfur_ui_collection_create(sulfur_ui_context *context,
    const sulfur_ui_collection_configuration *config, sulfur_ui_collection **collection);
void sulfur_ui_collection_destroy(sulfur_ui_collection *collection);
sulfur_ui_control *sulfur_ui_collection_control(sulfur_ui_collection *collection);
sulfur_status sulfur_ui_collection_set_model(sulfur_ui_collection *collection, size_t count,
    sulfur_ui_collection_model_function model, void *user);
sulfur_status sulfur_ui_collection_insert(sulfur_ui_collection *collection, const sulfur_ui_collection_item *item);
sulfur_status sulfur_ui_collection_update(sulfur_ui_collection *collection, const sulfur_ui_collection_item *item);
sulfur_status sulfur_ui_collection_remove(sulfur_ui_collection *collection, uint64_t id);
sulfur_status sulfur_ui_collection_move(sulfur_ui_collection *collection, uint64_t id, uint64_t parent_id, uint64_t before_id);
sulfur_status sulfur_ui_collection_set_view(sulfur_ui_collection *collection, sulfur_ui_collection_filter_function filter,
    sulfur_ui_collection_compare_function compare, void *user);
sulfur_status sulfur_ui_collection_select(sulfur_ui_collection *collection, uint64_t id, bool selected);
bool sulfur_ui_collection_is_selected(const sulfur_ui_collection *collection, uint64_t id);
sulfur_status sulfur_ui_collection_expand(sulfur_ui_collection *collection, uint64_t id, bool expanded);
sulfur_status sulfur_ui_collection_expand_all(sulfur_ui_collection *collection, bool expanded);
sulfur_status sulfur_ui_collection_scroll_to(sulfur_ui_collection *collection, uint64_t id);
size_t sulfur_ui_collection_visible_count(sulfur_ui_collection *collection);
sulfur_status sulfur_ui_collection_get_accessibility(sulfur_ui_collection *collection, uint64_t id,
    sulfur_ui_collection_accessibility *accessibility);

typedef enum sulfur_ui_collection_order {
    SULFUR_UI_COLLECTION_ORDER_MODEL,
    SULFUR_UI_COLLECTION_ORDER_PRESENTATION,
} sulfur_ui_collection_order;

/* MODEL lists every item depth-first in its current hierarchical order,
   including programmatic and drag reordering, independent of filtering,
   sorting and expansion. PRESENTATION lists the rows currently presented
   after filtering, sorting and expansion. With ids NULL and capacity 0, count
   receives the number of items; a smaller capacity returns
   SULFUR_STATUS_INVALID_RANGE with count set to the required capacity. */
sulfur_status sulfur_ui_collection_get_order(sulfur_ui_collection *collection, sulfur_ui_collection_order order,
    uint64_t *ids, size_t capacity, size_t *count);
/* Lists the direct children of parent_id, or root items for 0, in model order. */
sulfur_status sulfur_ui_collection_get_children(const sulfur_ui_collection *collection, uint64_t parent_id,
    uint64_t *ids, size_t capacity, size_t *count);
/* Copies the item's current state, including SULFUR_UI_ITEM_CHECKED. Text and
   pointers are borrowed until the item is updated or removed. */
sulfur_status sulfur_ui_collection_get_item(const sulfur_ui_collection *collection, uint64_t id,
    sulfur_ui_collection_item *item);

typedef struct sulfur_ui_table sulfur_ui_table;

typedef enum sulfur_ui_table_axis {
    SULFUR_UI_TABLE_ROWS,
    SULFUR_UI_TABLE_COLUMNS,
} sulfur_ui_table_axis;

typedef enum sulfur_ui_table_frozen {
    SULFUR_UI_TABLE_SCROLLING,
    SULFUR_UI_TABLE_FROZEN_LEADING,
    SULFUR_UI_TABLE_FROZEN_TRAILING,
} sulfur_ui_table_frozen;

enum {
    SULFUR_UI_TABLE_TRACK_HIDDEN = 1U << 0,
    SULFUR_UI_TABLE_TRACK_EXPANDED = 1U << 1,
    SULFUR_UI_TABLE_TRACK_BRANCH = 1U << 2,
    SULFUR_UI_TABLE_TRACK_LAZY = 1U << 3,
    SULFUR_UI_TABLE_TRACK_RESIZABLE = 1U << 4,
    SULFUR_UI_TABLE_TRACK_REORDERABLE = 1U << 5,
    SULFUR_UI_TABLE_TRACK_DISABLED = 1U << 6,
    SULFUR_UI_TABLE_TRACK_SUMMARY_ONLY = 1U << 7,
};

enum {
    SULFUR_UI_TABLE_CELL_LAYOUT = 1U << 0,
    SULFUR_UI_TABLE_CELL_APPEARANCE = 1U << 1,
    SULFUR_UI_TABLE_CELL_STYLE = 1U << 2,
    SULFUR_UI_TABLE_CELL_SKIN = 1U << 3,
};

typedef struct sulfur_ui_table_style {
    uint32_t fields;
    sulfur_pane_layout layout;
    sulfur_pane_appearance appearance;
    const sulfur_ui_style *style;
    const sulfur_svg *skin;
} sulfur_ui_table_style;

typedef sulfur_status (*sulfur_ui_table_draw_function)(sulfur_graphics_target *target, sulfur_ui_rect bounds,
    double scale, void *user);

typedef struct sulfur_ui_table_content {
    const char *text;
    sulfur_graphics_texture *image;
    sulfur_graphics_image_region region;
    const sulfur_svg *icon;
    sulfur_ui_control *control;
    sulfur_pane *pane;
    sulfur_ui_table_draw_function draw;
    void *user;
} sulfur_ui_table_content;

typedef struct sulfur_ui_table_track_definition {
    sulfur_layout_size size;
    double minimum, maximum, preferred;
    sulfur_ui_table_frozen frozen;
    sulfur_ui_table_style style;
    sulfur_ui_table_style header_style, footer_style;
    sulfur_ui_table_content header, footer;
    uint32_t flags;
} sulfur_ui_table_track_definition;

typedef struct sulfur_ui_table_track {
    uint64_t id, parent_id;
    sulfur_ui_table_track_definition definition;
} sulfur_ui_table_track;

typedef struct sulfur_ui_table_cell {
    uint64_t row_id, column_id;
    const uint64_t *rows, *columns;
    size_t row_count, column_count;
    bool full_height, full_width;
    sulfur_ui_table_content content;
    sulfur_ui_table_style style;
} sulfur_ui_table_cell;

typedef enum sulfur_ui_table_selection {
    SULFUR_UI_TABLE_SELECT_CELL,
    SULFUR_UI_TABLE_SELECT_ROW,
    SULFUR_UI_TABLE_SELECT_COLUMN,
} sulfur_ui_table_selection;

typedef enum sulfur_ui_table_event_kind {
    SULFUR_UI_TABLE_SELECTION_CHANGED,
    SULFUR_UI_TABLE_ACTIVATED,
    SULFUR_UI_TABLE_EXPANDED,
    SULFUR_UI_TABLE_COLLAPSED,
    SULFUR_UI_TABLE_REQUEST_CHILDREN,
    SULFUR_UI_TABLE_VISIBILITY_CHANGED,
    SULFUR_UI_TABLE_RESIZED,
    SULFUR_UI_TABLE_REORDERED,
    SULFUR_UI_TABLE_SORT_CHANGED,
    SULFUR_UI_TABLE_FILTER_CHANGED,
    SULFUR_UI_TABLE_HEADER_ACTIVATED,
    SULFUR_UI_TABLE_EDIT_STARTED,
    SULFUR_UI_TABLE_EDIT_COMMITTED,
    SULFUR_UI_TABLE_EDIT_CANCELLED,
} sulfur_ui_table_event_kind;

typedef struct sulfur_ui_table_event {
    uint64_t context_id, control_id, row_id, column_id, parent_id;
    sulfur_ui_table_axis axis;
    sulfur_ui_table_event_kind kind;
    sulfur_ui_activation_source source;
    double extent;
    bool selected, visible;
} sulfur_ui_table_event;

extern const sulfur_event_type sulfur_ui_table_event_type;

typedef sulfur_status (*sulfur_ui_table_track_model_function)(size_t index, sulfur_ui_table_track *track, void *user);
typedef sulfur_status (*sulfur_ui_table_cell_model_function)(uint64_t row_id, uint64_t column_id,
    sulfur_ui_table_content *content, sulfur_ui_table_style *style, void *user);
typedef void (*sulfur_ui_table_release_cell_function)(uint64_t row_id, uint64_t column_id,
    const sulfur_ui_table_content *content, void *user);
typedef bool (*sulfur_ui_table_filter_function)(const sulfur_ui_table_track *track, void *user);
typedef int (*sulfur_ui_table_compare_function)(const sulfur_ui_table_track *left, const sulfur_ui_table_track *right,
    uint64_t column_id, void *user);
typedef sulfur_status (*sulfur_ui_table_edit_function)(uint64_t row_id, uint64_t column_id,
    sulfur_ui_table_event_kind action, void *user);

typedef struct sulfur_ui_table_sort_key {
    uint64_t column_id;
    bool descending;
} sulfur_ui_table_sort_key;

typedef struct sulfur_ui_table_configuration {
    sulfur_ui_table_style style;
    sulfur_ui_table_style header_style, footer_style, group_style;
    sulfur_ui_table_selection selection;
    bool multiple, alternating_rows, alternating_columns, separators;
    double separator_width;
    sulfur_graphics_color separator_color;
    double row_extent, column_extent, row_header_width, column_header_height;
    double row_footer_width, column_footer_height, indentation;
    sulfur_ui_table_edit_function edit;
    void *edit_user;
} sulfur_ui_table_configuration;

sulfur_status sulfur_ui_table_create(sulfur_ui_context *context, const sulfur_ui_table_configuration *config,
    sulfur_ui_table **table);
void sulfur_ui_table_destroy(sulfur_ui_table *table);
sulfur_ui_control *sulfur_ui_table_control(sulfur_ui_table *table);
sulfur_status sulfur_ui_table_set_track_model(sulfur_ui_table *table, sulfur_ui_table_axis axis, size_t count,
    sulfur_ui_table_track_model_function model, void *user);
sulfur_status sulfur_ui_table_set_cell_model(sulfur_ui_table *table, sulfur_ui_table_cell_model_function model,
    sulfur_ui_table_release_cell_function release, void *user);
sulfur_status sulfur_ui_table_insert_track(sulfur_ui_table *table, sulfur_ui_table_axis axis,
    const sulfur_ui_table_track *track, uint64_t before_id);
sulfur_status sulfur_ui_table_update_track(sulfur_ui_table *table, sulfur_ui_table_axis axis,
    const sulfur_ui_table_track *track);
sulfur_status sulfur_ui_table_remove_track(sulfur_ui_table *table, sulfur_ui_table_axis axis, uint64_t id);
sulfur_status sulfur_ui_table_move_track(sulfur_ui_table *table, sulfur_ui_table_axis axis,
    uint64_t id, uint64_t parent_id, uint64_t before_id);
sulfur_status sulfur_ui_table_get_track(const sulfur_ui_table *table, sulfur_ui_table_axis axis, uint64_t id,
    sulfur_ui_table_track *track);
sulfur_status sulfur_ui_table_set_track_expanded(sulfur_ui_table *table, sulfur_ui_table_axis axis, uint64_t id,
    bool expanded);
sulfur_status sulfur_ui_table_set_track_visible(sulfur_ui_table *table, sulfur_ui_table_axis axis, uint64_t id,
    bool visible);
sulfur_status sulfur_ui_table_resize_track(sulfur_ui_table *table, sulfur_ui_table_axis axis, uint64_t id, double extent);
sulfur_status sulfur_ui_table_reset_track_size(sulfur_ui_table *table, sulfur_ui_table_axis axis, uint64_t id);
sulfur_status sulfur_ui_table_autosize_track(sulfur_ui_table *table, sulfur_ui_table_axis axis, uint64_t id);
sulfur_status sulfur_ui_table_set_filter(sulfur_ui_table *table, sulfur_ui_table_axis axis,
    sulfur_ui_table_filter_function filter, void *user);
sulfur_status sulfur_ui_table_set_sort(sulfur_ui_table *table, sulfur_ui_table_axis axis,
    const sulfur_ui_table_sort_key *keys, size_t count, sulfur_ui_table_compare_function compare, void *user);
sulfur_status sulfur_ui_table_set_cell(sulfur_ui_table *table, const sulfur_ui_table_cell *cell);
sulfur_status sulfur_ui_table_set_text(sulfur_ui_table *table, uint64_t row_id, uint64_t column_id, const char *text);
sulfur_status sulfur_ui_table_remove_cell(sulfur_ui_table *table, uint64_t row_id, uint64_t column_id);
sulfur_status sulfur_ui_table_select(sulfur_ui_table *table, uint64_t row_id, uint64_t column_id, bool selected);
sulfur_status sulfur_ui_table_select_range(sulfur_ui_table *table, uint64_t first_row, uint64_t first_column,
    uint64_t last_row, uint64_t last_column);
bool sulfur_ui_table_is_selected(const sulfur_ui_table *table, uint64_t row_id, uint64_t column_id);
sulfur_status sulfur_ui_table_set_scroll(sulfur_ui_table *table, double x, double y);
sulfur_status sulfur_ui_table_get_scroll(sulfur_ui_table *table, sulfur_pane_scroll *scroll);
sulfur_status sulfur_ui_table_edit(sulfur_ui_table *table, uint64_t row_id, uint64_t column_id,
    sulfur_ui_table_event_kind action);
sulfur_status sulfur_ui_table_get_accessibility(sulfur_ui_table *table, uint64_t row_id, uint64_t column_id,
    sulfur_ui_accessibility *accessibility);

#ifdef __cplusplus
}
#endif

#endif
