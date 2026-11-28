#ifndef SULFUR_UI_INTERNAL_H
#define SULFUR_UI_INTERNAL_H

#include <sulfur/ui.h>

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
} sulfur_ui_skin;

typedef struct sulfur_ui_checkbox_skin_entry {
    sulfur_ui_checkbox_layer layer;
    sulfur_ui_checkbox_value value;
    sulfur_ui_checkbox_appearance appearance;
    sulfur_ui_skin skin;
} sulfur_ui_checkbox_skin_entry;

struct sulfur_ui_checkbox {
    sulfur_ui_button *button;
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

struct sulfur_ui_control {
    sulfur_ui_context *context;
    sulfur_ui_button *button;
    uint64_t id;
    sulfur_ui_rect bounds;
    double min_width;
    double min_height;
    double max_width;
    double max_height;
    sulfur_ui_insets padding;
    sulfur_ui_insets margin;
    int32_t stacking;
    bool enabled;
    bool visible;
    bool focusable;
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
};

struct sulfur_ui_button {
    sulfur_ui_control control;
    sulfur_ui_checkbox *checkbox;
    char *text;
    sulfur_ui_style style;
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
    double image_width;
    double image_height;
    sulfur_ui_skin skins[SULFUR_UI_VISUAL_STATE_COUNT];
    sulfur_ui_skin overlays[SULFUR_UI_VISUAL_STATE_COUNT];
    bool hovered;
    bool pressed;
    bool armed;
    bool selected;
    bool toggle;
    bool default_action;
    bool repeated;
    uint64_t repeat_delay_ns;
    uint64_t repeat_interval_ns;
    sulfur_event_timer repeat_timer;
};

struct sulfur_ui_context {
    sulfur_ui_config config;
    sulfur_event_subscription subscription;
    sulfur_ui_theme theme;
    sulfur_ui_button **buttons;
    size_t button_count;
    size_t button_capacity;
    uint64_t next_control_id;
    sulfur_ui_button *focused;
    sulfur_ui_button *capture;
    sulfur_ui_button *keyboard_active;
    sulfur_ui_activation_source capture_source;
    uint64_t capture_contact_id;
    uint64_t last_touch_ns;
    bool shift_down;
    double pointer_x;
    double pointer_y;
    bool pointer_known;
    bool dirty;
    bool notification_pending;
    sulfur_status last_error;
    sulfur_graphics_geometry *quad;
};

void sulfur_ui_mark_dirty(sulfur_ui_context *context);
void sulfur_ui_resort(sulfur_ui_context *context);
void sulfur_ui_notify_dirty(sulfur_ui_context *context);
sulfur_status sulfur_ui_queue(sulfur_ui_context *context,
    const sulfur_ui_button *button, sulfur_ui_event_kind kind,
    sulfur_ui_activation_source source, uint64_t timestamp);
sulfur_status sulfur_ui_cancel_button(sulfur_ui_button *button,
                                      uint64_t timestamp);
sulfur_status sulfur_ui_activate_internal(sulfur_ui_button *button,
    sulfur_ui_activation_source source, uint64_t timestamp);
sulfur_status sulfur_ui_start_repeat(sulfur_ui_button *button);
void sulfur_ui_stop_repeat(sulfur_ui_button *button);
sulfur_status sulfur_ui_hit_control(sulfur_ui_control *control,
    double local_x, double local_y, bool *inside);
sulfur_status sulfur_ui_button_render(sulfur_ui_button *button,
    sulfur_graphics_target *target, double scale);
void sulfur_ui_button_release_resources(sulfur_ui_button *button);
void sulfur_ui_skin_release(sulfur_ui_skin *skin);
sulfur_status sulfur_ui_skin_draw(sulfur_ui_context *context,
    sulfur_ui_skin *skin, sulfur_ui_rect bounds, sulfur_graphics_target *target,
    double scale, sulfur_graphics_color tint);
sulfur_status sulfur_ui_button_draw_content(sulfur_ui_button *button,
    sulfur_ui_rect bounds, sulfur_graphics_target *target, double scale,
    const sulfur_ui_style_values *values);
sulfur_status sulfur_ui_button_measure_content(const sulfur_ui_button *button,
    const sulfur_ui_style_values *values, double *width, double *height);
void sulfur_ui_checkbox_release(sulfur_ui_checkbox *checkbox);
void sulfur_ui_checkbox_release_resources(sulfur_ui_checkbox *checkbox);
sulfur_status sulfur_ui_checkbox_activate_internal(sulfur_ui_checkbox *checkbox,
    sulfur_ui_activation_source source, uint64_t timestamp);
sulfur_status sulfur_ui_checkbox_render(sulfur_ui_checkbox *checkbox,
    sulfur_graphics_target *target, double scale);
void sulfur_ui_style_resolve(sulfur_ui_theme theme,
    const sulfur_ui_style *style, const sulfur_ui_button_state *state,
    sulfur_ui_style_values *values);

#endif
