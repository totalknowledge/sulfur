#include "tests/integration/visual_example.h"

#include <sulfur/ui.h>
#include <sulfur/window.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

sulfur_status sulfur_ui_example_open(const char *title, uint32_t width, uint32_t height,
    sulfur_event_loop *loop, sulfur_window_context **windows, sulfur_window **window,
    sulfur_input_context **input, sulfur_graphics_context **graphics);
sulfur_status sulfur_ui_example_label(sulfur_graphics_target *target, const char *text,
    float x, float baseline, float size, bool dark);
sulfur_status sulfur_ui_example_dispatch(sulfur_event_loop *loop, sulfur_event_context *events);

enum { width = 760, height = 454 };

typedef enum command {
    THEME, RESET, STACK, VISIBILITY, CREATE, PANE, COMMAND_COUNT,
} command;

typedef struct gallery {
    sulfur_ui_context *ui;
    sulfur_window *window;
    sulfur_pane *direct;
    sulfur_pane *buffered;
    sulfur_pane *toolbar;
    sulfur_svg *art;
    sulfur_ui_button *commands[COMMAND_COUNT];
    sulfur_ui_button *overlap;
    sulfur_ui_button *skinned;
    sulfur_ui_button *optional;
    sulfur_ui_button *added;
    sulfur_ui_checkbox *checkboxes[2];
    sulfur_ui_slider *sliders[2];
    sulfur_status status;
    bool dark;
    bool button_on_top;
    bool optional_visible;
    bool buffered_active;
    bool redraw;
    bool scaled;
} gallery;

static sulfur_status add_button(gallery *demo, const char *label, sulfur_ui_rect bounds,
    sulfur_ui_button **button)
{
    sulfur_status status = sulfur_ui_button_create(demo->ui, button);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_text(*button, label);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_bounds(*button, bounds);
    return status;
}

static sulfur_status reset_values(gallery *demo)
{
    sulfur_status status = sulfur_ui_checkbox_set_value(demo->checkboxes[0],
        SULFUR_UI_CHECKBOX_UNCHECKED, true);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_value(demo->checkboxes[1], SULFUR_UI_CHECKBOX_CHECKED, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_slider_set_value(demo->sliders[0], 35.0, true);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_slider_set_value(demo->sliders[1], 68.0, true);
    return status;
}

static sulfur_status run_command(gallery *demo, command action)
{
    switch (action) {
    case THEME:
        demo->dark = !demo->dark;
        return sulfur_ui_set_theme(demo->ui, demo->dark ? SULFUR_UI_THEME_DARK : SULFUR_UI_THEME_LIGHT);
    case RESET:
        return reset_values(demo);
    case STACK:
        demo->button_on_top = !demo->button_on_top;
        return sulfur_ui_control_set_stacking(sulfur_ui_button_control(demo->overlap),
            demo->button_on_top ? 1 : -1);
    case VISIBILITY:
        demo->optional_visible = !demo->optional_visible;
        return sulfur_ui_button_set_visible(demo->optional, demo->optional_visible);
    case CREATE:
        if (demo->added != NULL) {
            sulfur_ui_button_destroy(demo->added);
            demo->added = NULL;
            return SULFUR_STATUS_SUCCESS;
        }
        return add_button(demo, "Reset values", (sulfur_ui_rect){515, 290, 164, 38}, &demo->added);
    case PANE: {
        demo->buffered_active = !demo->buffered_active;
        if (demo->window == NULL) return SULFUR_STATUS_SUCCESS;
        sulfur_status status = sulfur_pane_set_visible(demo->direct, !demo->buffered_active);
        return status == SULFUR_STATUS_SUCCESS
            ? sulfur_pane_set_visible(demo->buffered, demo->buffered_active) : status;
    }
    case COMMAND_COUNT:
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_event_flow control_event(const void *payload, void *user)
{
    const sulfur_ui_event *event = payload;
    gallery *demo = user;
    if (event->context_id != 1U || event->kind != SULFUR_UI_ACTIVATED ||
        demo->status != SULFUR_STATUS_SUCCESS) {
        return SULFUR_EVENT_CONTINUE;
    }
    for (command action = THEME; action < COMMAND_COUNT; ++action) {
        if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(demo->commands[action]))) {
            demo->status = run_command(demo, action);
            return SULFUR_EVENT_CONTINUE;
        }
    }
    if (event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(demo->added)) ||
        event->control_id == sulfur_ui_control_id(sulfur_ui_button_control(demo->skinned))) {
        demo->status = reset_values(demo);
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow window_event(const void *payload, void *user)
{
    const sulfur_window_event *event = payload;
    gallery *demo = user;
    if (event->window == demo->window) demo->redraw = true;
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status setup(gallery *demo, sulfur_event_context *events)
{
    const char *labels[] = {"Light / dark", "Reset values", "Swap overlap",
                            "Show / hide", "Add / remove", "Switch pane"};
    sulfur_status status = sulfur_pane_create_detached(&demo->toolbar);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_set_layout(demo->toolbar, &(sulfur_pane_layout){
            .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 9});
    }
    const sulfur_layout_item item = {.width = {SULFUR_LAYOUT_SIZE_FIXED, 110},
        .height = {SULFUR_LAYOUT_SIZE_FIXED, 36}};
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < COMMAND_COUNT; ++i) {
        status = sulfur_ui_button_create(demo->ui, &demo->commands[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_button_set_text(demo->commands[i], labels[i]);
        }
        sulfur_ui_control *control = sulfur_ui_button_control(demo->commands[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_pane_insert_control(demo->toolbar, control, i, &item);
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_navigation_order(control, 10);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_arrange(demo->toolbar, (sulfur_layout_rect){24, 363, width - 48, 36});
    }
    static const char artwork[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 120 44'>"
        "<g id='action'><rect x='1' y='1' width='118' height='42' rx='10' fill='#285d70' "
        "stroke='#69c7c0' stroke-width='2'/><path d='M9 22l5-5 5 5-5 5z M101 22l5-5 5 5-5 5z' "
        "fill='#a0eee0'/></g>"
        "<g id='check'><rect x='2' y='2' width='116' height='40' rx='12' fill='#275f7c'/>"
        "<path d='M38 22l13 10 29-22' fill='none' stroke='#b6ffec' stroke-width='7'/></g>"
        "<g id='track'><rect width='120' height='44' rx='16' fill='#244151'/></g>"
        "<g id='handle'><rect x='4' y='2' width='112' height='40' rx='11' fill='#75d9cb' "
        "stroke='#244151' stroke-width='4'/></g></svg>";
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_svg_load_string(artwork, &demo->art);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_button(demo, "Toggle", (sulfur_ui_rect){34, 127, 154, 41}, &demo->overlap);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_toggle(demo->overlap, true);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_control_set_stacking(sulfur_ui_button_control(demo->overlap), -1);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_button(demo, "Reset values", (sulfur_ui_rect){415, 127, 170, 43}, &demo->skinned);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_button_set_skin_svg(demo->skinned, SULFUR_UI_VISUAL_NORMAL,
            demo->art, "action", SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    sulfur_ui_style style;
    sulfur_ui_style_init(&style, SULFUR_UI_STYLE_STANDARD);
    style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
        .fields = SULFUR_UI_STYLE_TEXT, .values.text = {1, 1, 1, 1}};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_style(demo->skinned, &style);
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < 2U; ++i) {
        status = sulfur_ui_checkbox_create(demo->ui, &demo->checkboxes[i]);
        sulfur_ui_control *checkbox = sulfur_ui_checkbox_control(demo->checkboxes[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_checkbox_set_text(demo->checkboxes[i], i == 0U ? "Overlap" : "Three states");
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_ui_rect bounds = i == 0U ? (sulfur_ui_rect){150, 158, 104, 42}
                                           : (sulfur_ui_rect){415, 177, 175, 39};
            status = sulfur_ui_control_set_bounds(checkbox, bounds);
        }
        if (status == SULFUR_STATUS_SUCCESS && i == 0U) {
            status = sulfur_ui_control_set_navigation_order(checkbox, -1);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_slider_create(demo->ui, &demo->sliders[i]);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_ui_control_set_bounds(sulfur_ui_slider_control(demo->sliders[i]),
                (sulfur_ui_rect){i == 0U ? 34 : 415, 238, 294, 36});
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_slider_set_wheel_increment(demo->sliders[i], 5.0);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_slider_set_value_display(demo->sliders[i], true);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_set_three_state(demo->checkboxes[1], true);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_checkbox_set_skin_svg(demo->checkboxes[1], SULFUR_UI_CHECKBOX_INDICATOR,
            SULFUR_UI_CHECKBOX_CHECKED, SULFUR_UI_CHECKBOX_NORMAL, demo->art,
            "check", SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_skin_svg(demo->sliders[1], SULFUR_UI_SLIDER_TRACK,
            SULFUR_UI_VISUAL_NORMAL, demo->art, "track", SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_skin_svg(demo->sliders[1], SULFUR_UI_SLIDER_HANDLE,
            SULFUR_UI_VISUAL_NORMAL, demo->art, "handle", SULFUR_UI_SKIN_STRETCH, (sulfur_ui_insets){0});
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_slider_set_update_mode(demo->sliders[1], SULFUR_UI_SLIDER_COMMIT_ON_RELEASE);
    }
    sulfur_ui_button *disabled = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = add_button(demo, "Disabled", (sulfur_ui_rect){34, 290, 105, 38}, &disabled);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_enabled(disabled, false);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = add_button(demo, "Optional", (sulfur_ui_rect){149, 290, 105, 38}, &demo->optional);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_button_set_visible(demo->optional, false);
    if (status == SULFUR_STATUS_SUCCESS) status = reset_values(demo);
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_ui_event_type, 0, control_event, demo, &subscription);
    }
    return status;
}

/* Everything here follows the theme, the scaling or the visible pane, and each of those redraws the
   interface. It is drawn in the interface's logical space, so it scales with the controls. */
static sulfur_status backdrop(sulfur_ui_context *ui, sulfur_graphics_target *target, float scale, void *user)
{
    (void)scale;
    const gallery *demo = user;
    const sulfur_graphics_color card = demo->dark
        ? (sulfur_graphics_color){.13f, .18f, .23f, 1} : (sulfur_graphics_color){.98f, .99f, 1, 1};
    sulfur_ui_presentation view;
    sulfur_status status = sulfur_ui_get_presentation(ui, &view);
    if (status == SULFUR_STATUS_SUCCESS && demo->scaled) {
        status = sulfur_graphics_fill_rect(target, 0, 0, (float)view.logical_width, (float)view.logical_height,
            demo->dark ? (sulfur_graphics_color){.10f, .15f, .20f, 1} : (sulfur_graphics_color){.86f, .90f, .94f, 1});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_fill_rounded_rect(target, 24, 88, 333, 254, 12, card);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_fill_rounded_rect(target, 405, 88, 331, 254, 12, card);
    char title[96];
    (void)snprintf(title, sizeof title, "Sulfur Controls  /  %s pane",
        demo->buffered_active ? "Buffered" : "Direct");
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_example_label(target, title, 24, 38, 24, demo->dark);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_example_label(target, "Click or touch. Tab and Shift+Tab move focus. Space activates. Arrows adjust sliders.",
            24, 66, 14, demo->dark);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_example_label(target, "Standard", 34, 114, 16, demo->dark);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_example_label(target, "SVG artwork", 415, 114, 16, demo->dark);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_ui_example_label(target, "The checkbox is first in Tab order in either stacking position.",
            24, 431, 14, demo->dark);
    }
    return status;
}

static sulfur_graphics_color background(const gallery *demo)
{
    return demo->dark ? (sulfur_graphics_color){.08f, .12f, .16f, 1} : (sulfur_graphics_color){.92f, .95f, .97f, 1};
}

static sulfur_status draw(gallery *demo, sulfur_pane *pane)
{
    sulfur_status status = sulfur_pane_set_appearance(pane, &(sulfur_pane_appearance){
        .background = background(demo), .opacity = 1});
    return status == SULFUR_STATUS_SUCCESS ? sulfur_ui_render_pane(demo->ui, pane, backdrop, demo, NULL) : status;
}

/* The same frame without a pane to keep it in. */
static sulfur_status draw_by_hand(gallery *demo, sulfur_graphics_target *target)
{
    sulfur_ui_presentation view;
    sulfur_status status = sulfur_graphics_clear(target, background(demo));
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_get_presentation(demo->ui, &view);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_set_orthographic(target, (float)(-view.offset_x / view.scale_x),
            (float)((width - view.offset_x) / view.scale_x), (float)(-view.offset_y / view.scale_y),
            (float)((height - view.offset_y) / view.scale_y));
    }
    if (status == SULFUR_STATUS_SUCCESS) status = backdrop(demo->ui, target, 1, demo);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_ui_render(demo->ui, target, 1) : status;
}

static sulfur_status headless_input(gallery *demo, sulfur_event_context *events)
{
    sulfur_input_event touch = {.kind = SULFUR_INPUT_CONTACT_BEGAN,
        .device_id = 1U, .contact_id = 7U, .x = 203.0, .y = 181.0};
    bool handled = false;
    sulfur_status status = sulfur_ui_handle_input(demo->ui, &touch, &handled);
    if (status == SULFUR_STATUS_SUCCESS && !handled) return SULFUR_STATUS_INITIALIZATION_FAILED;
    touch.kind = SULFUR_INPUT_CONTACT_ENDED;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_handle_input(demo->ui, &touch, &handled);
    sulfur_ui_checkbox_value checked = SULFUR_UI_CHECKBOX_UNCHECKED;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_checkbox_get_value(demo->checkboxes[0], &checked);
    if (status == SULFUR_STATUS_SUCCESS && checked != SULFUR_UI_CHECKBOX_CHECKED) {
        return SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    const command actions[] = {CREATE, CREATE, CREATE, VISIBILITY, STACK, THEME, PANE};
    for (size_t i = 0; status == SULFUR_STATUS_SUCCESS && i < sizeof actions / sizeof actions[0]; ++i) {
        status = sulfur_ui_button_activate(demo->commands[actions[i]]);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_dispatch(events, 0, NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = demo->status;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_focus_next(demo->ui, false);
    return status;
}

static sulfur_status check_pixels(sulfur_graphics_target *target)
{
    const size_t size = (size_t)width * height * 4U;
    uint8_t *pixels = malloc(size);
    if (pixels == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = sulfur_graphics_target_read_rgba8(target, pixels, size);
    if (status == SULFUR_STATUS_SUCCESS &&
        memcmp(pixels, pixels + ((size_t)100 * width + 46U) * 4U, 3U) == 0) {
        status = SULFUR_STATUS_INITIALIZATION_FAILED;
    }
    free(pixels);
    return status;
}

static sulfur_status headless_frames(gallery *demo, sulfur_event_context *events,
    sulfur_graphics_context *graphics)
{
    sulfur_graphics_target *direct = NULL;
    sulfur_status status = sulfur_graphics_offscreen_target_create(graphics, width, height, &direct);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_begin(direct, width, height, 1);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_by_hand(demo, direct);
        sulfur_status end = sulfur_graphics_end(direct);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = check_pixels(direct);
    if (status == SULFUR_STATUS_SUCCESS) status = headless_input(demo, events);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_create_virtual(graphics, width, height, &demo->buffered);
    if (status == SULFUR_STATUS_SUCCESS) status = draw(demo, demo->buffered);
    /* The primitives draw the same pane, and give the target back for the pixel check. */
    sulfur_graphics_target *buffered = NULL;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_frame_begin(demo->buffered, &buffered);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = draw_by_hand(demo, buffered);
        sulfur_status end = sulfur_pane_frame_end(demo->buffered);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = check_pixels(buffered);
    sulfur_graphics_target_destroy(direct);
    return status;
}

static sulfur_status window_frames(gallery *demo, sulfur_event_loop *loop,
    sulfur_event_context *events, sulfur_window_information *info, uint32_t limit)
{
    sulfur_pane_configuration config = {.bounds = {0, 0, info->logical_width, info->logical_height},
        .visible = !demo->buffered_active, .stacking_order = 1};
    sulfur_status status = sulfur_pane_create(demo->window, &config, &demo->direct);
    config.buffered = true;
    config.visible = demo->buffered_active;
    config.stacking_order = 2;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_create(demo->window, &config, &demo->buffered);
    sulfur_event_subscription subscription = 0U;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_event_on(events, &sulfur_window_event_type, 0, window_event, demo, &subscription);
    }
    uint32_t frames = 0;
    while (status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(demo->window)) {
        status = sulfur_window_get_information(demo->window, info);
        if (status == SULFUR_STATUS_SUCCESS && !info->minimized &&
            (limit != 0 || demo->redraw || sulfur_ui_is_dirty(demo->ui))) {
            if (info->logical_width != config.bounds.width || info->logical_height != config.bounds.height) {
                config.bounds.width = info->logical_width;
                config.bounds.height = info->logical_height;
                status = sulfur_pane_set_bounds(demo->direct, &config.bounds);
                if (status == SULFUR_STATUS_SUCCESS) status = sulfur_pane_set_bounds(demo->buffered, &config.bounds);
                if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_set_region(demo->ui,
                    info->id, 0, 0, info->logical_width, info->logical_height);
            }
            sulfur_pane *pane = demo->buffered_active ? demo->buffered : demo->direct;
            sulfur_graphics_target *target = NULL;
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_window_frame_begin(demo->window, &target);
            }
            if (status == SULFUR_STATUS_SUCCESS) {
                status = draw(demo, pane);
                if (status != SULFUR_STATUS_SUCCESS) fprintf(stderr, "Control rendering: %s\n", sulfur_status_string(status));
                sulfur_status end = sulfur_window_frame_end(demo->window);
                if (status == SULFUR_STATUS_SUCCESS) status = end;
            }
            demo->redraw = false;
            if (status == SULFUR_STATUS_SUCCESS && ++frames == limit) break;
        }
        if (status == SULFUR_STATUS_SUCCESS) {
            status = limit != 0 && !info->minimized ? sulfur_event_loop_poll(loop) : sulfur_event_loop_wait(loop);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_example_dispatch(loop, events);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_last_error(demo->ui);
        if (status == SULFUR_STATUS_SUCCESS) status = demo->status;
    }
    if (status == SULFUR_STATUS_SUCCESS) printf("Sulfur Controls: %u window frames\n", frames);
    return status;
}

int main(int argc, char **argv)
{
    const bool headless = argc == 2 && strcmp(argv[1], "--headless") == 0;
    const bool buffered = argc > 1 && strcmp(argv[1], "--buffered") == 0;
    if (buffered) {
        --argc;
        ++argv;
    }
    /* --scale MODE lays the gallery out at its 760x454 reference size and presents it scaled. */
    static const char *const modes[] = {"fixed", "stretch", "fit", "fill", "width", "height"};
    int scale_mode = -1;
    if (argc > 2 && strcmp(argv[1], "--scale") == 0) {
        for (int i = 0; i < 6; ++i) {
            if (strcmp(argv[2], modes[i]) == 0) scale_mode = i;
        }
        if (scale_mode < 0) {
            fputs("--scale takes fixed, stretch, fit, fill, width or height\n", stderr);
            return 1;
        }
        argc -= 2;
        argv += 2;
    }
    uint32_t limit = 0;
    if (!headless && !sulfur_example_frame_options(argc, argv, &limit)) {
        fputs("Usage: controls [--headless | [--buffered] [--scale MODE] [--window | --once | --frames N]]\n", stderr);
        return 1;
    }
    gallery demo = {.buffered_active = buffered, .redraw = true, .scaled = scale_mode >= 0};
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_window_information info = {.logical_width = width, .logical_height = height, .display_scale = 1};
    sulfur_status status = sulfur_event_context_create(NULL, &events);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_event_loop_create(events, NULL, &loop);
    if (status == SULFUR_STATUS_SUCCESS && headless) status = sulfur_graphics_context_create(&graphics);
    if (status == SULFUR_STATUS_SUCCESS && !headless) {
        status = sulfur_ui_example_open("Sulfur Controls", demo.scaled ? width * 3 / 2 : width,
            demo.scaled ? height * 5 / 4 : height, loop, &windows,
            &demo.window, &input, &graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_window_get_information(demo.window, &info);
    }
    const sulfur_ui_configuration config = {.events = events, .loop = loop, .input = input,
        .graphics = graphics, .context_id = 1U, .window_id = info.id,
        .width = info.logical_width, .height = info.logical_height};
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_ui_context_create(&config, &demo.ui);
    if (status == SULFUR_STATUS_SUCCESS && demo.scaled) {
        status = sulfur_ui_set_scaling(demo.ui, &(sulfur_ui_scaling){width, height, (sulfur_ui_scale_mode)scale_mode});
    }
    if (status == SULFUR_STATUS_SUCCESS) status = setup(&demo, events);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = headless ? headless_frames(&demo, events, graphics)
                          : window_frames(&demo, loop, events, &info, limit);
    }
    if (headless) sulfur_pane_destroy(demo.buffered);
    else sulfur_window_destroy(demo.window);
    sulfur_ui_context_destroy(demo.ui);
    sulfur_pane_destroy(demo.toolbar);
    sulfur_svg_destroy(demo.art);
    if (headless && graphics != NULL) {
        sulfur_status end = sulfur_graphics_context_destroy(graphics);
        if (status == SULFUR_STATUS_SUCCESS) status = end;
    }
    sulfur_window_context_destroy(windows);
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Sulfur Controls failed: %s\n", sulfur_status_string(status));
        return 1;
    }
    if (headless) puts("Sulfur Controls: 2 offscreen frames, touch and control lifecycle verified");
    return 0;
}
