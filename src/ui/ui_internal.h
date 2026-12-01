#ifndef SULFUR_UI_INTERNAL_H
#define SULFUR_UI_INTERNAL_H

#include <sulfur/ui.h>
#include "window/window_internal.h"

typedef struct sulfur_ui_skin {
    const sulfur_svg *document;
    sulfur_svg *owned_document;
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

typedef struct sulfur_ui_control_ops {
    void (*destroy)(sulfur_ui_control *control);
    void (*release_graphics)(sulfur_ui_control *control);
    sulfur_status (*measure)(const sulfur_ui_control *control, double *width, double *height);
    sulfur_status (*render)(sulfur_ui_control *control,
        sulfur_graphics_target *target, double scale);
    void (*accessibility)(const sulfur_ui_control *control, sulfur_ui_accessibility *info);
    sulfur_status (*interact)(sulfur_ui_control *control,
        const sulfur_ui_interaction *interaction, bool *handled);
    sulfur_status (*input)(sulfur_ui_control *control, const sulfur_input_event *event,
        sulfur_ui_activation_source source, uint32_t code, bool *handled);
    sulfur_status (*activate)(sulfur_ui_control *control,
        sulfur_ui_activation_source source, uint64_t timestamp);
    bool (*is_default)(const sulfur_ui_control *control);
} sulfur_ui_control_ops;

struct sulfur_ui_control {
    sulfur_ui_context *context;
    struct sulfur_ui_modal *modal;
    sulfur_pane *layout_parent;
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
    bool accepts_input;
    bool destroying;
    bool focused;
    bool focus_visible;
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
};

typedef struct sulfur_ui_checkbox_skin_entry {
    sulfur_ui_checkbox_layer layer;
    sulfur_ui_checkbox_value value;
    sulfur_ui_checkbox_appearance appearance;
    sulfur_ui_skin skin;
} sulfur_ui_checkbox_skin_entry;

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
    sulfur_ui_checkbox_skin_entry *skins;
    size_t skin_count;
    size_t skin_capacity;
};

struct sulfur_ui_slider {
    sulfur_ui_control control;
    sulfur_ui_style style;
    double minimum;
    double maximum;
    double value;
    double preview;
    double step;
    double keyboard_increment;
    double page_increment;
    double wheel_increment;
    double track_thickness;
    double handle_width;
    double handle_height;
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
    bool selected;
    bool toggle;
    bool default_action;
    bool repeated;
    uint64_t repeat_delay_ns;
    uint64_t repeat_interval_ns;
    sulfur_event_timer repeat_timer;
};

struct sulfur_ui_modal {
    sulfur_ui_context *context;
    sulfur_pane *layout_pane;
    uint64_t id;
    bool open;
    bool blocking;
    bool passive;
    bool content_size;
    sulfur_ui_modal_position position;
    sulfur_ui_modal_side side;
    sulfur_ui_modal_alignment alignment;
    sulfur_ui_rect bounds;
    sulfur_ui_rect anchor_rect;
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
    sulfur_ui_modal_render_fn render;
    void *render_user;
    uint64_t sequence;
};

struct sulfur_ui_context {
    sulfur_ui_config config;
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
    double render_scale;
    sulfur_status last_error;
    sulfur_graphics_geometry *quad;
};

sulfur_ui_insets sulfur_ui_control_padding(const sulfur_ui_control *control);
sulfur_ui_modal *sulfur_ui_control_modal(const sulfur_ui_control *control);
sulfur_status sulfur_ui_render_control(sulfur_ui_control *control, sulfur_graphics_target *target, double scale);
void sulfur_ui_mark_dirty(sulfur_ui_context *context);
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
    double local_x, double local_y, bool *inside);
void sulfur_ui_skin_release(sulfur_ui_skin *skin);
void sulfur_ui_skin_release_texture(sulfur_ui_skin *skin);
sulfur_ui_skin *sulfur_ui_skin_active(const sulfur_ui_visual *state, sulfur_ui_skin *slots);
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

#endif
