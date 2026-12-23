#ifndef SULFUR_UI_MODAL_H
#define SULFUR_UI_MODAL_H

#include <stdbool.h>
#include <stdint.h>
#include <sulfur/event.h>
#include <sulfur/graphics.h>
#include <sulfur/graphics_svg.h>
#include <sulfur/ui/button.h>
#include <sulfur/ui/control.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_context sulfur_ui_context;
typedef struct sulfur_ui_modal sulfur_ui_modal;

typedef enum sulfur_ui_modal_position {
    SULFUR_UI_MODAL_EXPLICIT,
    SULFUR_UI_MODAL_ANCHORED,
    SULFUR_UI_MODAL_POINTER,
    SULFUR_UI_MODAL_CENTERED,
} sulfur_ui_modal_position;

typedef enum sulfur_ui_modal_side {
    SULFUR_UI_MODAL_ABOVE,
    SULFUR_UI_MODAL_BELOW,
    SULFUR_UI_MODAL_LEFT,
    SULFUR_UI_MODAL_RIGHT,
} sulfur_ui_modal_side;

typedef enum sulfur_ui_modal_alignment {
    SULFUR_UI_MODAL_ALIGN_START,
    SULFUR_UI_MODAL_ALIGN_CENTER,
    SULFUR_UI_MODAL_ALIGN_END,
} sulfur_ui_modal_alignment;

typedef enum sulfur_ui_modal_close_reason {
    SULFUR_UI_MODAL_CLOSED_PROGRAMMATIC,
    SULFUR_UI_MODAL_CLOSED_OUTSIDE,
    SULFUR_UI_MODAL_CLOSED_ESCAPE,
    SULFUR_UI_MODAL_CLOSED_CONTROLLER,
    SULFUR_UI_MODAL_CLOSED_PARENT,
    SULFUR_UI_MODAL_CLOSED_OWNER,
    SULFUR_UI_MODAL_CLOSED_TIMEOUT,
    SULFUR_UI_MODAL_CLOSED_ACTION,
} sulfur_ui_modal_close_reason;

typedef enum sulfur_ui_modal_event_kind {
    SULFUR_UI_MODAL_OPENED,
    SULFUR_UI_MODAL_CLOSED,
    SULFUR_UI_MODAL_DISMISSED,
    SULFUR_UI_MODAL_POSITION_CHANGED,
    SULFUR_UI_MODAL_SIZE_CHANGED,
} sulfur_ui_modal_event_kind;

typedef struct sulfur_ui_modal_event {
    uint64_t context_id;
    uint64_t modal_id;
    sulfur_ui_modal_event_kind kind;
    sulfur_ui_modal_close_reason reason;
    uint64_t monotonic_ns;
} sulfur_ui_modal_event;

extern const sulfur_event_type sulfur_ui_modal_event_type;

typedef struct sulfur_ui_modal_appearance {
    sulfur_graphics_color background;
    sulfur_graphics_color border;
    double border_thickness;
    double corner_radius;
    sulfur_ui_insets padding;
    bool shadow;
    bool dim_background;
    sulfur_graphics_color dim_color;
} sulfur_ui_modal_appearance;

typedef struct sulfur_ui_modal_dismissal {
    bool outside_press;
    bool escape;
    bool controller_cancel;
    bool owner_destruction;
    bool window_lost_focus;
    bool consume_outside_press;
    bool click_through;
} sulfur_ui_modal_dismissal;

typedef struct sulfur_ui_modal_boundary_behavior {
    bool flip;
    bool shift;
    bool restrict_dimensions;
    bool allow_overflow;
} sulfur_ui_modal_boundary_behavior;

typedef void (*sulfur_ui_modal_render_function)(sulfur_ui_modal *modal,
    sulfur_graphics_target *target, double scale, void *user);

typedef enum sulfur_ui_modal_variant {
    SULFUR_UI_MODAL_TOOLTIP,
    SULFUR_UI_MODAL_DIALOG,
    SULFUR_UI_MODAL_CARD,
    SULFUR_UI_MODAL_POPOVER,
    SULFUR_UI_MODAL_NOTIFICATION,
} sulfur_ui_modal_variant;

typedef enum sulfur_ui_modal_tone {
    SULFUR_UI_MODAL_INFORMATION,
    SULFUR_UI_MODAL_SUCCESS,
    SULFUR_UI_MODAL_WARNING,
    SULFUR_UI_MODAL_ERROR,
    SULFUR_UI_MODAL_CONFIRMATION,
} sulfur_ui_modal_tone;

enum {
    SULFUR_UI_MODAL_ON_HOVER = 1U << 0,
    SULFUR_UI_MODAL_ON_FOCUS = 1U << 1,
    SULFUR_UI_MODAL_ON_CLICK = 1U << 2,
};

typedef struct sulfur_ui_modal_variant_configuration {
    sulfur_ui_modal_variant variant;
    sulfur_ui_modal_tone tone;
    uint32_t activation;
    const char *title;
    const char *text;
    const sulfur_svg *icon;
    sulfur_graphics_texture *image;
    sulfur_graphics_image_region image_region;
    uint64_t open_delay_ns, close_delay_ns, timeout_ns, animation_ns;
    bool blocking, acquire_focus, dim_background, outside_press;
    bool follow_pointer, anchor_indicator, pause_on_hover, stack_notifications;
    bool close_button, draggable, resizable;
} sulfur_ui_modal_variant_configuration;

typedef struct sulfur_ui_modal_result_event {
    uint64_t context_id, modal_id, action_id;
    sulfur_ui_modal_close_reason reason;
} sulfur_ui_modal_result_event;

extern const sulfur_event_type sulfur_ui_modal_result_event_type;

typedef enum sulfur_ui_file_selector_mode {
    SULFUR_UI_SELECT_FILE,
    SULFUR_UI_SELECT_DIRECTORY,
} sulfur_ui_file_selector_mode;

typedef struct sulfur_ui_file_selector_configuration {
    sulfur_ui_file_selector_mode mode;
    const char *initial_directory;
    const char *title;
    bool show_hidden;
    bool (*accept_file)(const char *filename, void *user);
    void *user;
} sulfur_ui_file_selector_configuration;

/* Creates a reusable dialog on the UI owner thread. Open and destroy it with
   the modal API. Strings are copied, user is borrowed. The optional predicate
   receives a basename and never hides directories. A NULL directory starts in
   the working directory. Large listings yield between batches when a loop is
   configured. Without a loop navigation is synchronous. */
sulfur_status sulfur_ui_file_selector_create(sulfur_ui_context *context,
    const sulfur_ui_file_selector_configuration *config, sulfur_ui_modal **modal);
/* On SULFUR_UI_MODAL_CLOSED, returns the confirmed absolute path, or NULL
   for cancellation. The path is borrowed until the next open or destruction. */
const char *sulfur_ui_file_selector_path(const sulfur_ui_modal *modal);

typedef struct sulfur_ui_color_selector_configuration {
    const char *title;
    sulfur_graphics_color initial_color;
} sulfur_ui_color_selector_configuration;

/* Creates a reusable color dialog. Supply finite RGBA components from 0 to 1.
   Open and destroy it with the usual modal functions. */
sulfur_status sulfur_ui_color_selector_create(sulfur_ui_context *context,
    const sulfur_ui_color_selector_configuration *config, sulfur_ui_modal **modal);
/* Returns the initial or most recently confirmed color. Dismissing the dialog
   leaves it unchanged. Read it on SULFUR_UI_MODAL_CLOSED for the matching ID. */
sulfur_status sulfur_ui_color_selector_get_color(const sulfur_ui_modal *modal, sulfur_graphics_color *color);

typedef struct sulfur_ui_datetime_selector sulfur_ui_datetime_selector;

typedef enum sulfur_ui_datetime_kind {
    SULFUR_UI_SELECT_DATE,
    SULFUR_UI_SELECT_TIME,
    SULFUR_UI_SELECT_DATE_TIME,
} sulfur_ui_datetime_kind;

/* Gregorian civil date (years 1–9999) and 24-hour time, without a time zone.
   Unused components are ignored on input and read back as zero. */
typedef struct sulfur_ui_datetime {
    int year, month, day, hour, minute;
} sulfur_ui_datetime;

typedef struct sulfur_ui_datetime_configuration {
    sulfur_ui_datetime_kind kind;
    sulfur_ui_datetime initial;
    bool time_dropdown; /* Offer half-hour shortcuts alongside the minute-precision fields. */
} sulfur_ui_datetime_configuration;

/* Populate a caller-owned empty pane with a row of fields. The selector owns
   its controls and popups and is released when the UI context is destroyed. */
sulfur_status sulfur_ui_datetime_selector_create(sulfur_ui_context *context, sulfur_pane *row,
    const sulfur_ui_datetime_configuration *config, sulfur_ui_datetime_selector **selector);
void sulfur_ui_datetime_selector_destroy(sulfur_ui_datetime_selector *selector);
/* The first field identifies SULFUR_UI_DATETIME_CHANGED events after commit. */
sulfur_ui_control *sulfur_ui_datetime_selector_control(sulfur_ui_datetime_selector *selector);
sulfur_status sulfur_ui_datetime_selector_get_value(const sulfur_ui_datetime_selector *selector,
    sulfur_ui_datetime *value);
sulfur_status sulfur_ui_datetime_selector_set_value(sulfur_ui_datetime_selector *selector,
    sulfur_ui_datetime value);
sulfur_status sulfur_ui_datetime_selector_open_calendar(sulfur_ui_datetime_selector *selector);

sulfur_status sulfur_ui_modal_configure(sulfur_ui_modal *modal, const sulfur_ui_modal_variant_configuration *config);
void sulfur_ui_modal_dialog_configuration_default(sulfur_ui_modal_tone tone, sulfur_ui_modal_variant_configuration *config);
sulfur_status sulfur_ui_modal_get_regions(sulfur_ui_modal *modal,
    sulfur_pane **header, sulfur_pane **body, sulfur_pane **footer);
sulfur_status sulfur_ui_modal_add_action(sulfur_ui_modal *modal, uint64_t id, const char *label,
    bool default_action, bool cancel, bool closes, sulfur_ui_control **control);
sulfur_status sulfur_ui_modal_set_anchor_pane(sulfur_ui_modal *modal, sulfur_pane *pane,
    sulfur_ui_modal_side side, sulfur_ui_modal_alignment alignment, double spacing);
sulfur_status sulfur_ui_card_configure(sulfur_pane *pane, sulfur_pane *header, sulfur_pane *body,
    sulfur_pane *footer, const sulfur_ui_modal_appearance *appearance);
sulfur_status sulfur_ui_card_set_skin_svg(sulfur_ui_context *context, sulfur_pane *pane, const sulfur_svg *document);

sulfur_status sulfur_ui_modal_create(sulfur_ui_context *context,
                                     sulfur_ui_modal **modal);
void sulfur_ui_modal_destroy(sulfur_ui_modal *modal);
sulfur_status sulfur_ui_modal_get_pane(sulfur_ui_modal *modal, sulfur_pane **pane);
sulfur_status sulfur_ui_modal_open(sulfur_ui_modal *modal);
sulfur_status sulfur_ui_modal_close(sulfur_ui_modal *modal,
                                    sulfur_ui_modal_close_reason reason);
sulfur_status sulfur_ui_modal_toggle(sulfur_ui_modal *modal);
bool sulfur_ui_modal_is_open(const sulfur_ui_modal *modal);

sulfur_status sulfur_ui_modal_set_parent(sulfur_ui_modal *modal,
                                         sulfur_ui_modal *parent);
sulfur_status sulfur_ui_modal_set_owner(sulfur_ui_modal *modal,
                                        sulfur_ui_control *owner);
sulfur_status sulfur_ui_modal_set_bounds(sulfur_ui_modal *modal,
                                         sulfur_ui_rect bounds);
sulfur_status sulfur_ui_modal_get_bounds(const sulfur_ui_modal *modal,
                                         sulfur_ui_rect *bounds);
sulfur_status sulfur_ui_modal_set_explicit_position(sulfur_ui_modal *modal,
                                                     double x, double y);
sulfur_status sulfur_ui_modal_set_pointer_position(sulfur_ui_modal *modal,
                                                    double offset_x,
                                                    double offset_y);
sulfur_status sulfur_ui_modal_set_centered(sulfur_ui_modal *modal);
sulfur_status sulfur_ui_modal_set_anchor(sulfur_ui_modal *modal,
    sulfur_ui_control *anchor, sulfur_ui_modal_side side,
    sulfur_ui_modal_alignment alignment, double spacing,
    double offset_x, double offset_y);
sulfur_status sulfur_ui_modal_set_anchor_rect(sulfur_ui_modal *modal,
    sulfur_ui_rect anchor, sulfur_ui_modal_side side,
    sulfur_ui_modal_alignment alignment, double spacing,
    double offset_x, double offset_y);

sulfur_status sulfur_ui_modal_set_size_limits(sulfur_ui_modal *modal,
    double min_width, double min_height, double max_width, double max_height);
sulfur_status sulfur_ui_modal_set_fixed_size(sulfur_ui_modal *modal,
                                             double width, double height);
sulfur_status sulfur_ui_modal_set_content_size(sulfur_ui_modal *modal,
                                               bool enabled);
sulfur_status sulfur_ui_modal_set_boundary_behavior(sulfur_ui_modal *modal,
    sulfur_ui_modal_boundary_behavior behavior);

sulfur_status sulfur_ui_modal_set_blocking(sulfur_ui_modal *modal,
                                           bool blocking);
sulfur_status sulfur_ui_modal_set_passive(sulfur_ui_modal *modal,
                                          bool passive);
sulfur_status sulfur_ui_modal_set_initial_focus(sulfur_ui_modal *modal,
                                                sulfur_ui_control *control);
sulfur_status sulfur_ui_modal_set_dismissal(sulfur_ui_modal *modal,
    sulfur_ui_modal_dismissal dismissal);
sulfur_status sulfur_ui_modal_set_appearance(sulfur_ui_modal *modal,
    const sulfur_ui_modal_appearance *appearance);

sulfur_status sulfur_ui_modal_set_svg(sulfur_ui_modal *modal,
    const sulfur_svg *document, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_modal_set_svg_file(sulfur_ui_modal *modal,
    const char *path, sulfur_ui_skin_sizing sizing, sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_modal_set_svg_memory(sulfur_ui_modal *modal,
    const void *data, size_t byte_count, sulfur_ui_skin_sizing sizing,
    sulfur_ui_insets nine_slice);
sulfur_status sulfur_ui_modal_set_render(sulfur_ui_modal *modal,
    sulfur_ui_modal_render_function render, void *user);

sulfur_status sulfur_ui_modal_add_control(sulfur_ui_modal *modal,
                                          sulfur_ui_control *control);
sulfur_status sulfur_ui_modal_remove_control(sulfur_ui_modal *modal,
                                             sulfur_ui_control *control);
sulfur_status sulfur_ui_modal_clear_controls(sulfur_ui_modal *modal);
sulfur_status sulfur_ui_modal_reposition(sulfur_ui_modal *modal);
uint64_t sulfur_ui_modal_id(const sulfur_ui_modal *modal);

#ifdef __cplusplus
}
#endif

#endif
