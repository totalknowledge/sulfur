#ifndef SULFUR_UI_CONTROL_H
#define SULFUR_UI_CONTROL_H

#include <sulfur/graphics.h>
#include <sulfur/window.h>
#include <sulfur/input.h>
#include <sulfur/ui/style.h>
#include <sulfur/format/svg.h>

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_control sulfur_ui_control;
typedef struct sulfur_ui_context sulfur_ui_context;
typedef struct sulfur_ui_text_field sulfur_ui_text_field;

typedef enum sulfur_ui_content_layout {
    SULFUR_UI_CONTENT_TEXT_ONLY,
    SULFUR_UI_CONTENT_IMAGE_ONLY,
    SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT,
    SULFUR_UI_CONTENT_IMAGE_AFTER_TEXT,
    SULFUR_UI_CONTENT_IMAGE_ABOVE_TEXT,
    SULFUR_UI_CONTENT_IMAGE_BELOW_TEXT,
} sulfur_ui_content_layout;

typedef enum sulfur_ui_alignment {
    SULFUR_UI_ALIGN_START,
    SULFUR_UI_ALIGN_CENTER,
    SULFUR_UI_ALIGN_END,
} sulfur_ui_alignment;

typedef enum sulfur_ui_skin_sizing {
    SULFUR_UI_SKIN_STRETCH,
    SULFUR_UI_SKIN_CONTAIN,
    SULFUR_UI_SKIN_COVER,
    SULFUR_UI_SKIN_NATURAL,
    SULFUR_UI_SKIN_NINE_SLICE,
} sulfur_ui_skin_sizing;

typedef enum sulfur_ui_activation_source {
    SULFUR_UI_SOURCE_POINTER,
    SULFUR_UI_SOURCE_TOUCH,
    SULFUR_UI_SOURCE_KEYBOARD,
    SULFUR_UI_SOURCE_CONTROLLER,
    SULFUR_UI_SOURCE_PROGRAMMATIC,
} sulfur_ui_activation_source;

typedef struct sulfur_ui_rect {
    double x;
    double y;
    double width;
    double height;
} sulfur_ui_rect;

typedef sulfur_layout_insets sulfur_ui_insets;

typedef enum sulfur_ui_role {
    SULFUR_UI_ROLE_BUTTON,
    SULFUR_UI_ROLE_CHECKBOX,
    SULFUR_UI_ROLE_SLIDER,
    SULFUR_UI_ROLE_GENERIC,
    SULFUR_UI_ROLE_RADIO_BUTTON,
    SULFUR_UI_ROLE_SWITCH,
    SULFUR_UI_ROLE_MENU_BUTTON,
    SULFUR_UI_ROLE_MENU_ITEM,
    SULFUR_UI_ROLE_COMBOBOX,
    SULFUR_UI_ROLE_OPTION,
    SULFUR_UI_ROLE_SEPARATOR,
    SULFUR_UI_ROLE_TAB,
    SULFUR_UI_ROLE_SPLITTER,
    SULFUR_UI_ROLE_SCROLLBAR,
    SULFUR_UI_ROLE_TEXT_FIELD,
    SULFUR_UI_ROLE_LIST,
    SULFUR_UI_ROLE_LIST_ITEM,
    SULFUR_UI_ROLE_TREE,
    SULFUR_UI_ROLE_TREE_ITEM,
    SULFUR_UI_ROLE_PROGRESS,
    SULFUR_UI_ROLE_LABEL,
    SULFUR_UI_ROLE_TABLE,
    SULFUR_UI_ROLE_ROW,
    SULFUR_UI_ROLE_COLUMN_HEADER,
    SULFUR_UI_ROLE_CELL,
    SULFUR_UI_ROLE_DISCLOSURE,
    SULFUR_UI_ROLE_SPIN_BUTTON,
} sulfur_ui_role;

typedef struct sulfur_ui_accessibility {
    sulfur_ui_role role;
    const char *name;
    const char *description;
    sulfur_ui_rect bounds;
    bool enabled;
    bool visible;
    bool focused;
    bool selected;
    bool mixed;
    bool can_activate;
    bool has_numeric_value;
    double minimum_value;
    double maximum_value;
    double current_value;
    double step_size;
    bool vertical;
    uint64_t group_id;
    size_t position_in_group;
    size_t group_size;
} sulfur_ui_accessibility;

typedef bool (*sulfur_ui_hit_callback)(const sulfur_ui_control *control,
    double local_x, double local_y, void *user);

typedef enum sulfur_ui_hit_shape {
    SULFUR_UI_HIT_RECTANGLE,
    SULFUR_UI_HIT_ROUNDED,
    SULFUR_UI_HIT_ELLIPSE,
    SULFUR_UI_HIT_SVG_ALPHA,
    SULFUR_UI_HIT_CALLBACK,
} sulfur_ui_hit_shape;

typedef enum sulfur_ui_indicator_placement {
    SULFUR_UI_INDICATOR_LEADING,
    SULFUR_UI_INDICATOR_TRAILING,
    SULFUR_UI_INDICATOR_ABOVE,
    SULFUR_UI_INDICATOR_BELOW,
} sulfur_ui_indicator_placement;

typedef enum sulfur_ui_artwork_layer {
    SULFUR_UI_ARTWORK_BACKGROUND,
    SULFUR_UI_ARTWORK_INDICATOR,
    SULFUR_UI_ARTWORK_SELECTION_MARK,
    SULFUR_UI_ARTWORK_TRACK,
    SULFUR_UI_ARTWORK_THUMB,
    SULFUR_UI_ARTWORK_TRACK_CONTENT,
    SULFUR_UI_ARTWORK_OVERLAY,
    SULFUR_UI_ARTWORK_FOCUS,
    SULFUR_UI_ARTWORK_DECREMENT,
    SULFUR_UI_ARTWORK_INCREMENT,
} sulfur_ui_artwork_layer;

typedef enum sulfur_ui_artwork_appearance {
    SULFUR_UI_ARTWORK_NORMAL,
    SULFUR_UI_ARTWORK_HOVERED,
    SULFUR_UI_ARTWORK_PRESSED,
    SULFUR_UI_ARTWORK_DISABLED,
} sulfur_ui_artwork_appearance;

typedef struct sulfur_ui_artwork {
    sulfur_ui_artwork_layer layer;
    bool selected;
    sulfur_ui_artwork_appearance appearance;
    const char *element_id;
    sulfur_ui_skin_sizing sizing;
    sulfur_ui_insets nine_slice;
} sulfur_ui_artwork;

typedef enum sulfur_ui_text_wrap {
    SULFUR_UI_TEXT_WRAP_WORD,
    SULFUR_UI_TEXT_WRAP_CHARACTER,
    SULFUR_UI_TEXT_WRAP_NONE,
} sulfur_ui_text_wrap;

typedef sulfur_status (*sulfur_ui_text_validate_function)(const char *text, void *user);

/* All values must fit the given precision (0–9 decimal places), with a positive
   step and at most 15 significant decimal digits after scaling to integers. */
typedef struct sulfur_ui_numeric_configuration {
    double minimum, maximum, step, value;
    unsigned decimal_places;
    unsigned minimum_digits; /* Pad the integer part with leading zeros, up to 15 digits. */
} sulfur_ui_numeric_configuration;

typedef struct sulfur_ui_text_field_configuration {
    bool multiline;
    bool read_only;
    bool insert_tab;
    size_t min_lines;
    size_t max_lines;
    size_t max_characters;
    double line_height;
    sulfur_ui_text_wrap wrap;
    const char *placeholder;
    sulfur_ui_text_validate_function validate;
    void *validate_user;
    /* Copied when configured. Numeric mode supplies its own single-line validation. */
    const sulfur_ui_numeric_configuration *numeric;
    /* Single-line display modes. Passwords hide each grapheme. A digit format
       uses # for a visible digit, * for a masked digit and punctuation for
       separators. The field copies the pattern. Choose one mode per field. */
    bool password;
    const char *digit_format;
} sulfur_ui_text_field_configuration;

/* A colored range of a text field's text: length bytes starting at byte offset. */
typedef struct sulfur_ui_text_range {
    size_t offset;
    size_t length;
    sulfur_graphics_color color;
} sulfur_ui_text_range;

sulfur_status sulfur_ui_text_field_create(sulfur_ui_context *context, sulfur_ui_text_field **field);
void sulfur_ui_text_field_destroy(sulfur_ui_text_field *field);
sulfur_ui_control *sulfur_ui_text_field_control(sulfur_ui_text_field *field);
sulfur_status sulfur_ui_text_field_configure(sulfur_ui_text_field *field, const sulfur_ui_text_field_configuration *config);
sulfur_status sulfur_ui_text_field_set_text(sulfur_ui_text_field *field, const char *text);
/* Returns the raw value, including hidden characters. Selection offsets refer
   to this text. A formatted digit field stores only digits. */
const char *sulfur_ui_text_field_text(const sulfur_ui_text_field *field);
/* Borrowed display text, including any formatting and masking, without the placeholder. */
const char *sulfur_ui_text_field_display_text(const sulfur_ui_text_field *field);
/* Numeric fields commit on Enter, step or focus loss. Escape restores the
   committed value. Programmatic edits must be within the configured range. */
sulfur_status sulfur_ui_text_field_get_value(const sulfur_ui_text_field *field, double *value);
sulfur_status sulfur_ui_text_field_set_value(sulfur_ui_text_field *field, double value);
sulfur_status sulfur_ui_text_field_set_selection(sulfur_ui_text_field *field, size_t anchor, size_t caret);
sulfur_status sulfur_ui_text_field_get_selection(const sulfur_ui_text_field *field, size_t *anchor, size_t *caret);
const sulfur_pane *sulfur_ui_text_field_viewport(const sulfur_ui_text_field *field);
/* Replaces the field's colored ranges as a whole; count 0 clears them. Where ranges overlap, the later
 * one wins. Text outside every range keeps the style's text color. Edits shift and trim the ranges, and
 * an application that tokenizes the text sets them again after SULFUR_UI_TEXT_CHANGED. */
sulfur_status sulfur_ui_text_field_set_ranges(sulfur_ui_text_field *field,
    const sulfur_ui_text_range *ranges, size_t count);
size_t sulfur_ui_text_field_range_count(const sulfur_ui_text_field *field);
sulfur_status sulfur_ui_text_field_get_range(const sulfur_ui_text_field *field, size_t index,
    sulfur_ui_text_range *range);

sulfur_status sulfur_ui_label_create(sulfur_ui_context *context, sulfur_ui_control **label);
void sulfur_ui_label_destroy(sulfur_ui_control *label);
sulfur_status sulfur_ui_control_set_text(sulfur_ui_control *control, const char *text);
sulfur_status sulfur_ui_control_set_image(sulfur_ui_control *control, sulfur_graphics_texture *texture,
    sulfur_graphics_image_region region, double width, double height);
sulfur_status sulfur_ui_control_set_image_data(sulfur_ui_control *control, const sulfur_image *image);
sulfur_status sulfur_ui_control_set_icon(sulfur_ui_control *control,
    const sulfur_visual *visual, double width, double height);
sulfur_status sulfur_ui_control_set_svg_icon(sulfur_ui_control *control,
    const sulfur_svg *document, double width, double height);
sulfur_status sulfur_ui_control_set_content_layout(sulfur_ui_control *control, sulfur_ui_content_layout layout);
sulfur_status sulfur_ui_control_set_alignment(sulfur_ui_control *control,
    sulfur_ui_alignment horizontal, sulfur_ui_alignment vertical);
sulfur_status sulfur_ui_control_set_style(sulfur_ui_control *control, const sulfur_ui_style *style);
/* Forces the control's rendered visual state for authoring previews using real
   theme and skin resolution without mutating semantic state or live input. */
sulfur_status sulfur_ui_control_set_visual_state_override(sulfur_ui_control *control,
    bool enabled, sulfur_ui_visual_state state);
sulfur_status sulfur_ui_control_get_visual_state_override(const sulfur_ui_control *control,
    bool *enabled, sulfur_ui_visual_state *state);
sulfur_status sulfur_ui_control_set_indicator_placement(sulfur_ui_control *control,
    sulfur_ui_indicator_placement placement);
sulfur_status sulfur_ui_control_set_skin(sulfur_ui_control *control,
    const sulfur_ui_artwork *artwork, const sulfur_visual *visual);
sulfur_status sulfur_ui_control_set_skin_svg(sulfur_ui_control *control,
    const sulfur_ui_artwork *artwork, const sulfur_svg *document);
sulfur_status sulfur_ui_control_set_skin_memory(sulfur_ui_control *control,
    const sulfur_ui_artwork *artwork, const void *data, size_t byte_count);
sulfur_status sulfur_ui_control_set_skin_file(sulfur_ui_control *control,
    const sulfur_ui_artwork *artwork, const char *path);
sulfur_status sulfur_ui_control_invalidate_skins(sulfur_ui_control *control);
sulfur_status sulfur_ui_control_activate(sulfur_ui_control *control);

sulfur_status sulfur_pane_insert_control(sulfur_pane *pane, sulfur_ui_control *control,
    size_t position, const sulfur_layout_item *item);
sulfur_pane *sulfur_ui_control_get_pane(const sulfur_ui_control *control);
sulfur_status sulfur_ui_control_set_layout_border(sulfur_ui_control *control, sulfur_ui_insets border,
    sulfur_graphics_color color);
uint64_t sulfur_ui_control_id(const sulfur_ui_control *control);
sulfur_status sulfur_ui_control_set_bounds(sulfur_ui_control *control,
                                            sulfur_ui_rect bounds);
sulfur_status sulfur_ui_control_get_bounds(const sulfur_ui_control *control,
                                            sulfur_ui_rect *bounds);
sulfur_status sulfur_ui_control_set_size_limits(sulfur_ui_control *control,
    double min_width, double min_height, double max_width, double max_height);
sulfur_status sulfur_ui_control_set_visible(sulfur_ui_control *control, bool visible);
sulfur_status sulfur_ui_control_set_enabled(sulfur_ui_control *control, bool enabled);
sulfur_status sulfur_ui_control_set_focusable(sulfur_ui_control *control,
                                               bool focusable);
sulfur_status sulfur_ui_control_set_stacking(sulfur_ui_control *control,
                                              int32_t stacking);
sulfur_status sulfur_ui_control_set_navigation_order(sulfur_ui_control *control, int32_t order);
sulfur_status sulfur_ui_control_set_hit_testable(sulfur_ui_control *control, bool hit_testable);
sulfur_status sulfur_ui_control_set_accepts_input(sulfur_ui_control *control, bool accepts_input);
sulfur_status sulfur_ui_control_measure(const sulfur_ui_control *control, double *width, double *height);
sulfur_status sulfur_ui_control_set_padding(sulfur_ui_control *control,
                                             sulfur_ui_insets padding);
sulfur_status sulfur_ui_control_set_margin(sulfur_ui_control *control,
                                            sulfur_ui_insets margin);
sulfur_status sulfur_ui_control_set_accessibility(sulfur_ui_control *control,
    const char *name, const char *description);
sulfur_status sulfur_ui_control_get_accessibility(const sulfur_ui_control *control,
                                                   sulfur_ui_accessibility *info);
sulfur_status sulfur_ui_control_set_user_data(sulfur_ui_control *control,
                                               void *user_data);
void *sulfur_ui_control_user_data(const sulfur_ui_control *control);
sulfur_status sulfur_ui_control_set_hit_shape(sulfur_ui_control *control,
    sulfur_ui_hit_shape shape, double radius);
sulfur_status sulfur_ui_control_set_hit_callback(sulfur_ui_control *control,
    sulfur_ui_hit_callback callback, void *user);
sulfur_status sulfur_ui_control_set_hit_svg(sulfur_ui_control *control,
    const sulfur_svg *document, const char *element_id, uint8_t alpha_threshold);

#ifdef __cplusplus
}
#endif

#endif
