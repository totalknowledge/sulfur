#ifndef SULFUR_UI_INTERNAL_H
#define SULFUR_UI_INTERNAL_H

#include <sulfur/ui.h>
#include <sulfur/format.h>
#include "window/window_internal.h"


typedef struct sulfur_ui_skin {
    const sulfur_svg *document;
    sulfur_svg *owned_document;
    const sulfur_image *image;
    sulfur_visual *owned_visual;
    char *element_id;
    sulfur_ui_skin_sizing sizing;
    sulfur_ui_insets nine_slice;
    sulfur_graphics_texture *texture;
    uint32_t raster_width;
    uint32_t raster_height;
    double scale;
    uint64_t revision;
} sulfur_ui_skin;

typedef struct sulfur_ui_content {
    char *text;
    sulfur_ui_content_layout content_layout;
    sulfur_ui_alignment horizontal_alignment;
    sulfur_ui_alignment vertical_alignment;
    sulfur_graphics_texture *image_texture;
    sulfur_graphics_image_region image_region;
    const sulfur_image *image_data;
    const sulfur_svg *icon_svg;
    sulfur_graphics_texture *cached_icon;
    uint32_t cached_icon_width;
    uint32_t cached_icon_height;
    uint64_t cached_icon_revision;
    double image_width;
    double image_height;
} sulfur_ui_content;

typedef struct sulfur_ui_visual {
    bool enabled;
    bool hovered;
    bool pressed;
    bool selected;
    bool focus_visible;
} sulfur_ui_visual;

typedef struct sulfur_ui_press {
    bool pressed;
    bool armed;
} sulfur_ui_press;

typedef enum sulfur_ui_interaction_kind {
    SULFUR_UI_INTERACTION_BEGIN,
    SULFUR_UI_INTERACTION_MOVE,
    SULFUR_UI_INTERACTION_RELEASE,
    SULFUR_UI_INTERACTION_CANCEL,
    SULFUR_UI_INTERACTION_CONTACT_CANCEL,
} sulfur_ui_interaction_kind;

typedef struct sulfur_ui_interaction {
    sulfur_ui_interaction_kind kind;
    sulfur_ui_activation_source source;
    double x;
    double y;
    uint64_t timestamp;
} sulfur_ui_interaction;

typedef struct sulfur_ui_indicator {
    double width;
    double height;
    double gap;
    sulfur_ui_indicator_placement placement;
} sulfur_ui_indicator;

typedef struct sulfur_ui_layer_skin {
    unsigned layer;
    unsigned value;
    unsigned appearance;
    sulfur_ui_skin skin;
} sulfur_ui_layer_skin;

typedef struct sulfur_ui_layer_skins {
    sulfur_ui_layer_skin *entries;
    size_t count;
    size_t capacity;
} sulfur_ui_layer_skins;

typedef struct sulfur_ui_transition {
    struct sulfur_ui_transition *next;
    sulfur_ui_control *control;
    uint64_t start_ns;
    uint64_t duration_ns;
    double from;
    double to;
    bool repeating;
    void (*update)(sulfur_ui_control *control, double value);
} sulfur_ui_transition;

static inline bool sulfur_ui_expansion_set(bool *expanded, bool value)
{
    if (*expanded == value) {
        return false;
    }
    *expanded = value;
    return true;
}

typedef struct sulfur_ui_binary sulfur_ui_binary;
typedef sulfur_status (*sulfur_ui_indicator_draw_fn)(sulfur_ui_binary *binary,
    sulfur_ui_rect indicator, const sulfur_ui_visual *visual, const sulfur_ui_style_values *values,
    sulfur_graphics_target *target, double scale);

typedef struct sulfur_ui_control_ops {
    void (*destroy)(sulfur_ui_control *control);
    void (*release_graphics)(sulfur_ui_control *control);
    sulfur_status (*measure)(const sulfur_ui_control *control, double *width, double *height);
    sulfur_status (*height_for_width)(sulfur_ui_control *control, double width, double *height);
    void (*bounds_changed)(sulfur_ui_control *control);
    sulfur_status (*prepare_layout)(sulfur_ui_control *control);
    sulfur_status (*set_text)(sulfur_ui_control *control, const char *text);
    sulfur_status (*render)(sulfur_ui_control *control,
        sulfur_graphics_target *target, double scale);
    void (*accessibility)(const sulfur_ui_control *control, sulfur_ui_accessibility *info);
    sulfur_status (*interact)(sulfur_ui_control *control,
        const sulfur_ui_interaction *interaction, bool *handled);
    sulfur_status (*input)(sulfur_ui_control *control, const sulfur_input_event *event,
        sulfur_ui_activation_source source, uint32_t code, bool *handled);
    sulfur_status (*activate)(sulfur_ui_control *control,
        sulfur_ui_activation_source source, uint64_t timestamp);
    void (*hidden)(sulfur_ui_control *control);
    void (*disabled)(sulfur_ui_control *control);
    void (*focus_changed)(sulfur_ui_control *control, bool focused);
    bool (*focus_step)(sulfur_ui_control *control, bool reverse, bool entering);
    void (*pointer_entered)(sulfur_ui_control *control);
    void (*pointer_left)(sulfur_ui_control *control);
    void (*pointer_moved)(sulfur_ui_control *control, double x, double y);
    bool (*is_default)(const sulfur_ui_control *control);
} sulfur_ui_control_ops;

struct sulfur_ui_control {
    sulfur_ui_context *context;
    struct sulfur_ui_modal *modal;
    sulfur_pane *layout_parent;
    sulfur_pane *decoration_host;
    sulfur_ui_control *viewport_owner;
    bool decoration_outside_content;
    double hit_slop_x, hit_slop_y;
    sulfur_ui_selection_group *selection_group;
    bool standalone_selected;
    sulfur_ui_content *content;
    sulfur_ui_style *style;
    sulfur_ui_layer_skins *skins;
    unsigned artwork_layers;
    sulfur_ui_binary *binary;
    sulfur_ui_insets layout_border;
    sulfur_graphics_color layout_border_color;
    double layout_width, layout_height;
    bool layout_measure_valid;
    const sulfur_ui_control_ops *ops;
    sulfur_ui_control *retired_next;
    sulfur_ui_role role;
    uint64_t id;
    sulfur_ui_rect bounds;
    double min_width;
    double min_height;
    double max_width;
    double max_height;
    sulfur_ui_insets padding;
    sulfur_ui_insets margin;
    int32_t stacking;
    int32_t navigation_order;
    bool enabled;
    bool visible;
    bool focusable;
    bool hit_testable;
    bool touch_scrolls_on_drag;
    bool accepts_input;
    bool destroying;
    bool focused;
    bool focus_visible;
    bool visual_state_override_enabled;
    sulfur_ui_visual_state visual_state_override;
    char *accessible_name;
    char *description;
    void *user_data;
    sulfur_ui_hit_shape hit_shape;
    double hit_radius;
    sulfur_ui_hit_callback hit_callback;
    void *hit_user;
    const sulfur_svg *hit_svg;
    char *hit_element_id;
    uint8_t hit_threshold;
    sulfur_image *hit_mask;
    uint32_t hit_mask_width;
    uint32_t hit_mask_height;
    uint64_t hit_mask_revision;
    sulfur_ui_animation_pose animation;
    bool animation_active;
};

struct sulfur_ui_binary {
    sulfur_ui_control control;
    sulfur_ui_style style;
    sulfur_ui_content content;
    sulfur_ui_press press;
    sulfur_ui_indicator indicator;
    sulfur_ui_layer_skins skins;
};

struct sulfur_ui_checkbox {
    sulfur_ui_control control;
    sulfur_ui_style style;
    sulfur_ui_content content;
    sulfur_ui_press press;
    sulfur_ui_checkbox_value value;
    sulfur_ui_checkbox_placement placement;
    bool three_state;
    double indicator_width;
    double indicator_height;
    double indicator_radius;
    double indicator_border_width;
    double indicator_gap;
    double mark_width;
    sulfur_ui_layer_skins skins;
};

struct sulfur_ui_slider {
    sulfur_ui_control control;
    sulfur_ui_style style;
    sulfur_status (*draw_track)(sulfur_ui_slider *slider, sulfur_graphics_target *target,
        sulfur_ui_rect bounds, double start, double travel);
    double minimum;
    double maximum;
    double value;
    double upper;
    sulfur_ui_slider_thumb thumb;
    bool coincident;
    double preview;
    double step;
    double keyboard_increment;
    double page_increment;
    double wheel_increment;
    double track_thickness;
    double handle_width;
    double handle_height;
    double outline_width;
    sulfur_graphics_color outline_color;
    bool custom_outline;
    double drag_offset;
    sulfur_ui_activation_source drag_source;
    sulfur_ui_slider_orientation orientation;
    sulfur_ui_slider_update_mode update_mode;
    sulfur_ui_slider_track_click track_click;
    bool reversed;
    bool dragging;
    uint32_t tick_count;
    bool show_tick_labels;
    bool show_value;
    sulfur_ui_skin skins[SULFUR_UI_SLIDER_LAYER_COUNT][SULFUR_UI_VISUAL_STATE_COUNT];
};

struct sulfur_ui_button {
    sulfur_ui_control control;
    sulfur_ui_content content;
    sulfur_ui_style style;
    sulfur_ui_skin skins[SULFUR_UI_VISUAL_STATE_COUNT];
    sulfur_ui_skin overlays[SULFUR_UI_VISUAL_STATE_COUNT];
    sulfur_ui_press press;
    bool joined_before;
    bool joined_after;
    bool toggle;
    bool default_action;
    bool repeated;
    uint64_t repeat_delay_ns;
    uint64_t repeat_interval_ns;
    sulfur_event_timer repeat_timer;
};

typedef struct sulfur_ui_text_stop {
    size_t offset;
    size_t display_offset;
    double x;
    uint32_t codepoint;
    double leading, trailing;
} sulfur_ui_text_stop;

typedef struct sulfur_ui_text_line {
    size_t first, last;
    double width;
} sulfur_ui_text_line;

typedef struct sulfur_ui_text_snapshot {
    char *text;
    size_t anchor, caret;
} sulfur_ui_text_snapshot;

typedef struct sulfur_ui_text_history {
    sulfur_ui_text_snapshot items[24];
    size_t count;
} sulfur_ui_text_history;

typedef struct sulfur_ui_numeric {
    sulfur_ui_numeric_configuration config;
    int64_t scale, minimum, maximum, step, value;
    int pressed;
    bool armed;
    sulfur_event_timer repeat;
} sulfur_ui_numeric;

struct sulfur_ui_text_field {
    char *text;
    char *digit_format, *display;
    size_t digit_count, display_capacity;
    bool sensitive;
    char *preedit;
    char *placeholder;
    size_t caret;
    size_t anchor;
    size_t preedit_caret, preedit_start, preedit_end;
    sulfur_input_text_session_id session;
    sulfur_input_clipboard_request_id paste;
    sulfur_event_subscription clipboard;
    sulfur_ui_control *control;
    sulfur_status (*change)(sulfur_ui_control *control, const char *text);
    sulfur_ui_text_field_configuration config;
    sulfur_ui_numeric numeric;
    sulfur_pane *viewport;
    sulfur_ui_scrollbar *horizontal_bar, *vertical_bar;
    sulfur_ui_text_stop *stops;
    sulfur_ui_text_line *lines;
    size_t stop_count, stop_capacity, line_count, line_capacity;
    size_t dirty_at;
    uint64_t text_revision;
    sulfur_graphics_font *font;
    double font_size, line_height, baseline, wrap_width, extent_width, goal_x;
    bool cached_multiline, trailing, dragging, reveal, viewport_geometry_valid;
    sulfur_ui_text_wrap cached_wrap;
    sulfur_ui_activation_source source;
    uint64_t timestamp;
    sulfur_ui_text_history *undo, *redo;
    sulfur_ui_text_range *ranges;
    size_t range_count;
};

struct sulfur_ui_modal {
    sulfur_ui_context *context;
    sulfur_pane *layout_pane;
    uint64_t id;
    bool open;
    bool blocking;
    bool passive;
    bool content_size;
    bool fit_anchor_space;
    bool keep_owner_focus;
    bool dropdown_chain;
    void (*closed)(sulfur_ui_modal *modal, void *user);
    void (*destroyed)(void *user);
    void *lifecycle_user;
    sulfur_ui_modal_position position;
    sulfur_ui_modal_side side;
    sulfur_ui_modal_alignment alignment;
    sulfur_ui_rect bounds;
    sulfur_ui_rect anchor_rect;
    sulfur_ui_rect positioned_anchor;
    sulfur_ui_control *anchor;
    sulfur_ui_control *owner;
    sulfur_ui_modal *parent;
    double spacing;
    double offset_x;
    double offset_y;
    double min_width;
    double min_height;
    double max_width;
    double max_height;
    sulfur_ui_modal_boundary_behavior boundary;
    sulfur_ui_modal_dismissal dismissal;
    sulfur_ui_modal_appearance appearance;
    sulfur_ui_control *initial_focus;
    sulfur_ui_control *previous_focus;
    sulfur_ui_control **controls;
    size_t control_count;
    size_t control_capacity;
    sulfur_ui_skin skin;
    sulfur_ui_modal_render_function render;
    void *render_user;
    uint64_t sequence;
    struct sulfur_ui_modal_variation *variation;
};

/* What sulfur_ui_render_pane last drew into one pane. */
typedef struct sulfur_ui_pane_link {
    sulfur_pane_lifetime watch;
    struct sulfur_ui_pane_link *next;
    sulfur_ui_context *context;
    sulfur_pane *pane;
    uint64_t revision, frame_serial;
    double offset_x, offset_y;
    sulfur_ui_draw_function draw;
    void *user;
} sulfur_ui_pane_link;

struct sulfur_ui_context {
    bool rtl;
    uint64_t text_revision;
    sulfur_ui_configuration config;
    sulfur_ui_datetime_selector *datetime_selectors;
    sulfur_event_subscription subscription;
    sulfur_ui_theme theme;
    sulfur_ui_control **controls;
    sulfur_ui_control *retired_controls;
    size_t control_count;
    size_t control_capacity;
    size_t layout_control_count;
    uint64_t control_revision;
    sulfur_ui_modal **modals;
    size_t modal_count;
    size_t modal_capacity;
    bool refreshing_modals;
    sulfur_pane *notification_stack;
    sulfur_ui_selection_group *selection_groups;
    struct sulfur_ui_pane_decorations *pane_decorations;
    sulfur_ui_transition *transitions;
    sulfur_event_timer transition_timer;
    sulfur_ui_animation_track **animation_tracks;
    size_t animation_track_count;
    size_t animation_track_capacity;
    sulfur_ui_animation_group **animation_groups;
    size_t animation_group_count;
    size_t animation_group_capacity;
    sulfur_event_timer animation_timer;
    uint64_t animation_last_ns;
    double animation_time_scale;
    bool animations_enabled;
    uint64_t next_group_id;
    uint64_t next_control_id;
    uint64_t next_modal_id;
    sulfur_ui_control *focused;
    sulfur_ui_control *hovered;
    sulfur_ui_control *capture;
    sulfur_ui_control *keyboard_active;
    sulfur_input_device_id capture_device;
    sulfur_input_device_id keyboard_device;
    sulfur_input_device_id pointer_device;
    uint64_t capture_window;
    uint64_t keyboard_window;
    uint32_t keyboard_code;
    sulfur_ui_activation_source keyboard_source;
    uint64_t pointer_window;
    uint64_t last_touch_window;
    sulfur_input_device_id last_touch_device;
    double last_touch_x;
    double last_touch_y;
    unsigned operation_depth;
    sulfur_ui_activation_source capture_source;
    uint64_t capture_contact_id;
    uint64_t last_touch_ns;
    bool shift_down;
    double pointer_x;
    double pointer_y;
    bool pointer_known;
    sulfur_input_device_id scroll_device;
    uint64_t scroll_window;
    uint64_t scroll_contact;
    bool touch_scrolling;
    bool touch_scroll_moved;
    double touch_x, touch_y;
    bool dirty;
    bool notification_pending;
    /* revision advances with every change; drawn_revision is the one the last render drew. */
    uint64_t revision, drawn_revision;
    sulfur_ui_pane_link *pane_links;
    double render_scale;
    sulfur_ui_scaling scaling;
    bool scaling_enabled;
    sulfur_ui_preview_options preview;
    double present_width, present_height;
    double logical_scale_x, logical_scale_y;
    double logical_offset_x, logical_offset_y;
    sulfur_status last_error;
    sulfur_graphics_geometry *quad;
};

double sulfur_ui_axis_drag_fraction(double coordinate, double offset, double start, double travel);
void sulfur_ui_pane_decorations_destroy(sulfur_ui_context *context);
sulfur_status sulfur_ui_render_control_offset(sulfur_ui_control *control, sulfur_graphics_target *target,
    double scale, double offset_x, double offset_y);
typedef sulfur_status (*sulfur_ui_selection_changed_fn)(void *user, sulfur_ui_control *previous,
    sulfur_ui_control *selected, sulfur_ui_activation_source source, uint64_t timestamp);
void sulfur_ui_selection_set_callback(sulfur_ui_selection_group *group,
    sulfur_ui_selection_changed_fn callback, void *user);
void sulfur_ui_selection_rebase(sulfur_ui_selection_group *group, const sulfur_ui_modal *modal);
void sulfur_ui_selection_move(sulfur_ui_selection_group *group, uint64_t id, size_t position);
typedef struct sulfur_ui_selected_ids {
    uint64_t *ids;
    size_t count, capacity;
} sulfur_ui_selected_ids;
bool sulfur_ui_selection_ids_contains(const sulfur_ui_selected_ids *selection, uint64_t id);
sulfur_status sulfur_ui_selection_ids_set(sulfur_ui_selected_ids *selection, uint64_t id,
    bool selected, bool exclusive, bool *changed);
sulfur_status sulfur_ui_selection_ids_replace(sulfur_ui_selected_ids *selection, uint64_t *ids, size_t count,
    bool *changed);
void sulfur_ui_text_field_focus(sulfur_ui_text_field *field, bool focused);
void sulfur_ui_modal_refresh_variations(sulfur_ui_context *context, const sulfur_input_event *event);
bool sulfur_ui_modal_is_drawing(const sulfur_ui_modal *modal);
void sulfur_ui_text_field_release(sulfur_ui_text_field *field);
sulfur_status sulfur_ui_text_field_set(sulfur_ui_text_field *field, const char *text, bool select_all);
sulfur_status sulfur_ui_text_field_input(sulfur_ui_text_field *field, const sulfur_input_event *event,
    uint32_t code, bool *handled);
sulfur_status sulfur_ui_text_field_draw(sulfur_ui_text_field *field, sulfur_graphics_target *target,
    sulfur_ui_rect bounds, const sulfur_ui_style_values *values);
void sulfur_ui_scroll_control_into_view(sulfur_ui_control *control);

bool sulfur_ui_can_focus(const sulfur_ui_context *context, const sulfur_ui_control *control);
bool sulfur_ui_control_visible(const sulfur_ui_control *control);
bool sulfur_ui_control_preview_visible(const sulfur_ui_control *control);
sulfur_ui_modal *sulfur_ui_pane_modal(const sulfur_pane *pane);
uint64_t sulfur_ui_monotonic_ns(void);
double sulfur_ui_transition_value(const sulfur_ui_transition *transition);
sulfur_status sulfur_ui_transition_start(sulfur_ui_control *control, sulfur_ui_transition *transition,
    double to, uint64_t duration_ns);
void sulfur_ui_transition_stop(sulfur_ui_transition *transition);
void sulfur_ui_layer_skins_release(sulfur_ui_layer_skins *skins, bool destroy);
sulfur_ui_layer_skin *sulfur_ui_layer_skin_find(sulfur_ui_layer_skins *skins,
    unsigned layer, unsigned value, unsigned appearance);
sulfur_status sulfur_ui_layer_skin_set(sulfur_ui_control *control, sulfur_ui_layer_skins *skins,
    unsigned layer, unsigned value, unsigned appearance, const sulfur_svg *document,
    sulfur_svg *owned, const char *element_id, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_layer_skins_draw(sulfur_ui_context *context, sulfur_ui_layer_skins *skins,
    sulfur_ui_artwork_layer layer, const sulfur_ui_visual *visual, sulfur_ui_rect bounds,
    sulfur_graphics_target *target, double scale, double opacity, bool *drawn);
sulfur_status sulfur_ui_artwork_draw(sulfur_ui_binary *binary, sulfur_ui_artwork_layer layer,
    const sulfur_ui_visual *visual, sulfur_ui_rect bounds, sulfur_graphics_target *target,
    double scale, double opacity, bool *drawn);
sulfur_status sulfur_ui_indicator_measure(const sulfur_ui_control *control, const sulfur_ui_content *content,
    const sulfur_ui_indicator *indicator, const sulfur_ui_style_values *values, double *width, double *height);
void sulfur_ui_indicator_layout(const sulfur_ui_control *control, const sulfur_ui_content *content,
    const sulfur_ui_indicator *geometry, const sulfur_ui_style_values *values,
    sulfur_ui_rect *indicator, sulfur_ui_rect *label);
sulfur_status sulfur_ui_indicator_draw_label(sulfur_ui_control *control, sulfur_ui_content *content,
    sulfur_ui_rect label, const sulfur_ui_style_values *values, sulfur_graphics_target *target, double scale);
sulfur_status sulfur_ui_indicator_draw_surface(sulfur_ui_rect bounds, double radius, double border_width,
    const sulfur_ui_style_values *values, sulfur_graphics_target *target);
enum {
    SULFUR_UI_CORNER_TOP_LEFT = 1U,
    SULFUR_UI_CORNER_TOP_RIGHT = 2U,
    SULFUR_UI_CORNER_BOTTOM_RIGHT = 4U,
    SULFUR_UI_CORNER_BOTTOM_LEFT = 8U,
    SULFUR_UI_CORNERS_ALL = 15U,
};
/* Fills a ring of the given width just inside bounds, rounded with radius on the
   corners named in rounded and square on the rest. */
sulfur_status sulfur_ui_draw_focus_ring(sulfur_graphics_target *target, sulfur_ui_rect bounds,
    double radius, double width, unsigned rounded, sulfur_graphics_color color);
sulfur_status sulfur_ui_binary_init(sulfur_ui_context *context, sulfur_ui_binary *binary,
    const sulfur_ui_control_ops *ops, sulfur_ui_role role, sulfur_ui_indicator indicator,
    unsigned artwork_layers);
void sulfur_ui_binary_destroy(sulfur_ui_control *control);
void sulfur_ui_binary_release_graphics(sulfur_ui_control *control);
sulfur_status sulfur_ui_binary_measure(const sulfur_ui_control *control, double *width, double *height);
sulfur_status sulfur_ui_binary_interact(sulfur_ui_control *control,
    const sulfur_ui_interaction *interaction, bool *handled);
sulfur_status sulfur_ui_binary_render(sulfur_ui_control *control, sulfur_graphics_target *target,
    double scale, bool selected, sulfur_ui_indicator_draw_fn draw_indicator);
void sulfur_ui_control_redraw(sulfur_ui_control *control);
void sulfur_ui_button_arrange(sulfur_ui_button *button, sulfur_layout_rect bounds,
    sulfur_ui_control *previous_in_line);
bool sulfur_ui_selection_scope_allows(const sulfur_ui_control *control, const sulfur_ui_modal *modal);
void sulfur_ui_control_location_changed(sulfur_ui_control *control);
void sulfur_ui_selection_unlink(sulfur_ui_control *control);
void sulfur_ui_selection_context_destroy(sulfur_ui_context *context);
void sulfur_ui_dropdown_set_start_item(sulfur_ui_dropdown *dropdown, uint64_t id);
void sulfur_ui_dropdown_context_destroy(sulfur_ui_context *context);
sulfur_status sulfur_ui_selection_assign(sulfur_ui_control *control, sulfur_ui_selection_group *group);
bool sulfur_ui_selection_contains(const sulfur_ui_control *control);
sulfur_status sulfur_ui_selection_clear(sulfur_ui_selection_group *group,
    sulfur_ui_activation_source source, uint64_t timestamp, bool notify);
sulfur_status sulfur_ui_draw_disclosure(sulfur_graphics_target *target, sulfur_ui_rect bounds,
    double expanded, sulfur_graphics_color color);
sulfur_status sulfur_ui_selection_activate(sulfur_ui_control *control, sulfur_ui_activation_source source,
    uint64_t timestamp, bool notify);
const sulfur_ui_control *sulfur_ui_selection_tab_anchor(const sulfur_ui_control *control);
sulfur_ui_control *sulfur_ui_selection_tab_target(const sulfur_ui_control *control);
size_t sulfur_ui_selection_position(const sulfur_ui_control *control);
sulfur_status sulfur_ui_selection_input(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled);
sulfur_ui_insets sulfur_ui_control_padding(const sulfur_ui_control *control);
sulfur_ui_modal *sulfur_ui_control_modal(const sulfur_ui_control *control);
sulfur_status sulfur_ui_render_control(sulfur_ui_control *control, sulfur_graphics_target *target, double scale);
void sulfur_ui_mark_dirty(sulfur_ui_context *context);
void sulfur_ui_mark_clean(sulfur_ui_context *context);
void sulfur_ui_pane_changed(sulfur_ui_context *context, bool notify);
/* Renders like sulfur_ui_render, shifted by the link's offsets, with the link's pane backgrounds
   and draw callback behind the controls. */
sulfur_status sulfur_ui_render_link(sulfur_ui_context *context, sulfur_graphics_target *target,
    float scale, const sulfur_ui_pane_link *link);
sulfur_status sulfur_ui_pane_link_draw(const sulfur_ui_pane_link *link, sulfur_graphics_target *target,
    float scale);
void sulfur_ui_pane_links_destroy(sulfur_ui_context *context);
void sulfur_ui_resort(sulfur_ui_context *context);
void sulfur_ui_notify_dirty(sulfur_ui_context *context);
sulfur_status sulfur_ui_queue(sulfur_ui_context *context,
    const sulfur_ui_control *control, sulfur_ui_event_kind kind,
    sulfur_ui_activation_source source, uint64_t timestamp);
sulfur_status sulfur_ui_control_register(sulfur_ui_context *context, sulfur_ui_control *control,
    const sulfur_ui_control_ops *ops, sulfur_ui_role role, sulfur_ui_rect bounds);
void sulfur_ui_control_destroy(sulfur_ui_control *control);
void sulfur_ui_control_release_graphics(sulfur_ui_control *control);
sulfur_status sulfur_ui_control_cancel(sulfur_ui_control *control, uint64_t timestamp);
sulfur_ui_visual sulfur_ui_control_visual(const sulfur_ui_control *control,
    bool pressed, bool selected);
sulfur_status sulfur_ui_press_interact(sulfur_ui_control *control, sulfur_ui_press *press,
    const sulfur_ui_interaction *interaction, bool repeated, bool *handled);
sulfur_status sulfur_ui_press_input(sulfur_ui_control *control, const sulfur_input_event *event,
    sulfur_ui_activation_source source, uint32_t code, bool *handled);
void sulfur_ui_control_invalidate(sulfur_ui_control *control);
bool sulfur_ui_valid_insets(sulfur_ui_insets insets);
sulfur_status sulfur_ui_hit_control(sulfur_ui_control *control,
    double local_x, double local_y, bool allow_hidden, bool allow_disabled, bool *inside);
void sulfur_ui_skin_release(sulfur_ui_skin *skin);
void sulfur_ui_skin_release_texture(sulfur_ui_skin *skin);
sulfur_ui_skin *sulfur_ui_skin_active(const sulfur_ui_visual *state, sulfur_ui_skin *slots);
sulfur_status sulfur_ui_skin_replace_artwork(sulfur_ui_context *context, sulfur_ui_skin *skin,
    sulfur_ui_skin replacement, const char *element_id);
sulfur_status sulfur_ui_skin_replace(sulfur_ui_context *context, sulfur_ui_skin *skin,
    const sulfur_svg *document, sulfur_svg *owned, const char *element_id,
    sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_skin_draw(sulfur_ui_context *context,
    sulfur_ui_skin *skin, sulfur_ui_rect bounds, sulfur_graphics_target *target,
    double scale, sulfur_graphics_color tint);
sulfur_status sulfur_ui_modal_context_render(sulfur_ui_context *context,
    sulfur_graphics_target *target, double scale);
sulfur_status sulfur_ui_modal_context_hit_test(sulfur_ui_context *context,
    double x, double y, bool input_only, sulfur_ui_control **control);
sulfur_status sulfur_ui_hit_test_group(sulfur_ui_context *context, const sulfur_ui_modal *modal,
    double x, double y, bool input_only, sulfur_ui_control **control);
sulfur_status sulfur_ui_modal_context_handle_input(sulfur_ui_context *context,
    const sulfur_input_event *event, uint32_t code, bool controller, bool *handled);
void sulfur_ui_modal_context_destroy(sulfur_ui_context *context);
bool sulfur_ui_modal_allows_focus(const sulfur_ui_context *context, const sulfur_ui_control *control);
void sulfur_ui_modal_control_destroyed(sulfur_ui_context *context, sulfur_ui_control *control);
sulfur_status sulfur_ui_content_set_text(sulfur_ui_control *control, sulfur_ui_content *content, const char *text);
sulfur_status sulfur_ui_content_set_image(sulfur_ui_control *control, sulfur_ui_content *content,
    sulfur_graphics_texture *texture, sulfur_graphics_image_region region,
    double width, double height);
sulfur_status sulfur_ui_content_set_image_data(sulfur_ui_control *control, sulfur_ui_content *content,
                                               const sulfur_image *image);
sulfur_status sulfur_ui_content_set_svg_icon(sulfur_ui_control *control, sulfur_ui_content *content,
    const sulfur_svg *document, double width, double height);
sulfur_status sulfur_ui_content_set_content_layout(sulfur_ui_control *control, sulfur_ui_content *content,
                                                    sulfur_ui_content_layout layout);
sulfur_status sulfur_ui_content_set_alignment(sulfur_ui_control *control, sulfur_ui_content *content,
    sulfur_ui_alignment horizontal, sulfur_ui_alignment vertical);
size_t next_boundary(const char *text, size_t offset);
sulfur_status sulfur_ui_label_height(sulfur_ui_control *control, double width, double *height);
sulfur_status sulfur_ui_content_measure(const sulfur_ui_control *control, const sulfur_ui_content *content,
    const sulfur_ui_style_values *values, double *width, double *height);
sulfur_status sulfur_ui_content_draw(sulfur_ui_control *control, sulfur_ui_content *content,
    sulfur_ui_rect bounds, sulfur_ui_insets padding, sulfur_graphics_target *target, double scale,
    const sulfur_ui_style_values *values);
void sulfur_ui_content_release_texture(sulfur_ui_content *content);
sulfur_status sulfur_ui_style_set(sulfur_ui_control *control,
    sulfur_ui_style *destination, const sulfur_ui_style *style);
void sulfur_ui_style_resolve(sulfur_ui_theme theme,
    const sulfur_ui_style *style, const sulfur_ui_visual *state,
    sulfur_ui_style_values *values);

typedef struct sulfur_ui_animation_draw_state {
    sulfur_mat4f mapping;
    float clip[4];
    float modulate[4];
    bool pushed;
} sulfur_ui_animation_draw_state;
void sulfur_ui_animation_control_destroyed(sulfur_ui_control *control);
void sulfur_ui_animation_context_destroy(sulfur_ui_context *context);
void sulfur_ui_animation_accumulate_pane(const sulfur_pane *pane, sulfur_ui_animation_pose *pose);
void sulfur_ui_animation_accumulate_control(const sulfur_ui_control *control, sulfur_ui_animation_pose *pose);
bool sulfur_ui_animation_pose_is_identity(sulfur_ui_animation_pose pose);
sulfur_status sulfur_ui_animation_unmap_point(const sulfur_ui_control *control, double x, double y,
    double *local_x, double *local_y);
sulfur_status sulfur_ui_animation_begin_draw(sulfur_graphics_target *target, sulfur_ui_animation_pose pose,
    sulfur_ui_rect bounds, sulfur_ui_animation_draw_state *state);
sulfur_status sulfur_ui_animation_begin_control_draw(sulfur_graphics_target *target,
    const sulfur_ui_control *control, sulfur_ui_animation_draw_state *state);
sulfur_status sulfur_ui_animation_end_draw(sulfur_graphics_target *target, sulfur_ui_animation_draw_state *state);
double sulfur_ui_animation_ease_value(sulfur_ui_animation_ease ease, double t,
    double x1, double y1, double x2, double y2, double stiffness, double damping, double mass,
    double duration_s);

#endif
