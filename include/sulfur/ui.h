#ifndef SULFUR_UI_H
#define SULFUR_UI_H

#include <sulfur/ui/control.h>
#include <sulfur/ui/style.h>
#include <sulfur/ui/theme.h>
#include <sulfur/ui/button.h>
#include <sulfur/ui/checkbox.h>
#include <sulfur/ui/selection_group.h>
#include <sulfur/ui/radio_button.h>
#include <sulfur/ui/switch.h>
#include <sulfur/ui/slider.h>
#include <sulfur/ui/modal.h>
#include <sulfur/ui/dropdown.h>
#include <sulfur/ui/pane_decorations.h>
#include <sulfur/ui/collection.h>
#include <sulfur/ui/progress.h>
#include <sulfur/ui/animation.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_ui_context sulfur_ui_context;

typedef enum sulfur_ui_event_kind {
    SULFUR_UI_POINTER_ENTER,
    SULFUR_UI_POINTER_LEAVE,
    SULFUR_UI_PRESSED,
    SULFUR_UI_RELEASED,
    SULFUR_UI_CANCELLED,
    SULFUR_UI_ACTIVATED,
    SULFUR_UI_FOCUS_GAINED,
    SULFUR_UI_FOCUS_LOST,
    SULFUR_UI_SELECTED_CHANGED,
    SULFUR_UI_TEXT_CHANGED,
    SULFUR_UI_TEXT_SELECTION_CHANGED,
    SULFUR_UI_NUMERIC_VALUE_CHANGED,
    SULFUR_UI_DATETIME_CHANGED,
} sulfur_ui_event_kind;

typedef struct sulfur_ui_event {
    uint64_t context_id;
    uint64_t control_id;
    sulfur_ui_event_kind kind;
    sulfur_ui_activation_source source;
    uint64_t monotonic_ns;
} sulfur_ui_event;

extern const sulfur_event_type sulfur_ui_event_type;

typedef void (*sulfur_ui_invalidate_function)(void *user);

typedef struct sulfur_ui_input_bindings {
    uint32_t primary_button;
    uint32_t tab;
    uint32_t shift_left;
    uint32_t shift_right;
    uint32_t space;
    uint32_t enter;
    uint32_t escape;
    uint32_t left;
    uint32_t right;
    uint32_t up;
    uint32_t down;
    uint32_t home;
    uint32_t end;
    uint32_t page_up;
    uint32_t page_down;
    uint32_t controller_activate;
    uint32_t controller_next;
    uint32_t controller_previous;
    uint32_t slider_increase;
    uint32_t slider_decrease;
    uint32_t slider_page_increase;
    uint32_t slider_page_decrease;
    uint32_t controller_selection_next;
    uint32_t controller_selection_previous;
} sulfur_ui_input_bindings;

typedef struct sulfur_ui_configuration {
    sulfur_event_context *events;
    sulfur_input_context *input;
    sulfur_event_loop *loop;
    sulfur_graphics_context *graphics;
    uint64_t context_id;
    uint64_t window_id;
    int input_priority;
    sulfur_ui_input_bindings bindings;
    double origin_x;
    double origin_y;
    double width;
    double height;
    sulfur_ui_invalidate_function invalidate;
    void *invalidate_user;
    const char *(*widget_label)(const char *default_label, void *user);
    void *widget_label_user;
} sulfur_ui_configuration;

typedef enum sulfur_ui_scale_mode {
    SULFUR_UI_SCALE_FIXED,
    SULFUR_UI_SCALE_STRETCH,
    SULFUR_UI_SCALE_FIT,
    SULFUR_UI_SCALE_FILL,
    SULFUR_UI_SCALE_WIDTH,
    SULFUR_UI_SCALE_HEIGHT,
} sulfur_ui_scale_mode;
typedef struct sulfur_ui_scaling {
    double reference_width;
    double reference_height;
    sulfur_ui_scale_mode mode;
} sulfur_ui_scaling;
typedef struct sulfur_ui_presentation {
    double logical_width;
    double logical_height;
    double scale_x;
    double scale_y;
    double offset_x;
    double offset_y;
} sulfur_ui_presentation;
/* Authoring/preview mode options. Passing NULL to sulfur_ui_set_preview_options
   clears preview mode. When show_hidden is true, hidden controls participate in
   layout, render with hidden_opacity (0 selects the default 0.35), and can be
   returned by sulfur_ui_hit_test without mutating semantic visibility or live
   input routing. When hit_test_disabled is true, sulfur_ui_hit_test can also
   return disabled controls that remain hit-testable. */
typedef struct sulfur_ui_preview_options {
    bool show_hidden;
    bool hit_test_disabled;
    float hidden_opacity;
} sulfur_ui_preview_options;
sulfur_status sulfur_ui_context_create(const sulfur_ui_configuration *config,
                                        sulfur_ui_context **context);
void sulfur_ui_context_destroy(sulfur_ui_context *context);
sulfur_status sulfur_ui_set_region(sulfur_ui_context *context,
    uint64_t window_id, double x, double y, double width, double height);
sulfur_status sulfur_ui_set_scaling(sulfur_ui_context *context, const sulfur_ui_scaling *scaling);
sulfur_status sulfur_ui_get_presentation(const sulfur_ui_context *context,
    sulfur_ui_presentation *presentation);
sulfur_status sulfur_ui_set_preview_options(sulfur_ui_context *context,
    const sulfur_ui_preview_options *options);
sulfur_status sulfur_ui_get_preview_options(const sulfur_ui_context *context,
    sulfur_ui_preview_options *options);
sulfur_status sulfur_ui_to_logical(const sulfur_ui_context *context, double x, double y,
    double *logical_x, double *logical_y);
sulfur_status sulfur_ui_set_text_preferences(sulfur_ui_context *context,
    sulfur_graphics_font *const *fonts, size_t count, bool rtl);
sulfur_status sulfur_ui_set_theme(sulfur_ui_context *context, sulfur_ui_theme theme);
sulfur_status sulfur_ui_set_animations_enabled(sulfur_ui_context *context, bool enabled);
sulfur_status sulfur_ui_set_graphics(sulfur_ui_context *context,
                                     sulfur_graphics_context *graphics);
sulfur_status sulfur_ui_handle_input(sulfur_ui_context *context,
    const sulfur_input_event *event, bool *handled);
sulfur_status sulfur_ui_hit_test(sulfur_ui_context *context, double x, double y,
                                  sulfur_ui_control **control);
sulfur_status sulfur_ui_focus_next(sulfur_ui_context *context, bool reverse);
sulfur_status sulfur_ui_focus_control(sulfur_ui_context *context,
                                      sulfur_ui_control *control, bool visible);
sulfur_status sulfur_ui_get_focus(const sulfur_ui_context *context,
                                  sulfur_ui_control **control);
/* Draws an interface into a pane and reuses the pane's last frame while nothing has changed, so an
   application calls it once per frame without tracking what is dirty. It opens and closes the pane
   frame itself. A pane should show one context.

   A redraw records, back to front: the pane's own background; the backgrounds of the panes inside
   it, and of the detached pane trees that hold the context's controls; the optional draw callback;
   the controls; and the modals. Panes that have been given frames of their own are left out.
   Coordinates follow the context's region, so a pane may sit anywhere in its window.

   Changes to the controls, modals and decorations, and to the visibility, scroll, bounds, layout,
   appearance and children of the panes above, are noticed. What the draw callback reads is not:
   call sulfur_pane_invalidate when it would draw something else.

   Window panes are drawn inside a window frame. Draw a virtual pane before the panes that show its
   texture. A hidden or empty-sized pane succeeds without drawing. draw, user and redrawn may be
   NULL; redrawn reports whether the interface was recorded again.

   For full control, use sulfur_ui_is_dirty, sulfur_pane_frame_reuse, sulfur_pane_frame_begin,
   sulfur_ui_render and sulfur_pane_frame_end, which this is built from. */
typedef sulfur_status (*sulfur_ui_draw_function)(sulfur_ui_context *context,
    sulfur_graphics_target *target, float scale, void *user);
sulfur_status sulfur_ui_render_pane(sulfur_ui_context *context, sulfur_pane *pane,
    sulfur_ui_draw_function draw, void *user, bool *redrawn);
sulfur_status sulfur_ui_render(sulfur_ui_context *context,
                                sulfur_graphics_target *target, float scale);
bool sulfur_ui_is_dirty(const sulfur_ui_context *context);
void sulfur_ui_clear_dirty(sulfur_ui_context *context);
sulfur_status sulfur_ui_last_error(const sulfur_ui_context *context);

#ifdef __cplusplus
}
#endif

#endif
