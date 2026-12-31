#include "tests/integration/visual_example.h"

#include <sulfur/ui.h>

#include <inttypes.h>
#include "input/input_codes.h"
#include <stdio.h>

enum { demo_width = 780, demo_height = 580 };

typedef struct gallery {
    sulfur_window *window;
    sulfur_input_context *input;
    sulfur_input_device_id controller;
    uint64_t window_id;
    sulfur_ui_context *ui;
    sulfur_pane *root;
    sulfur_pane *owned_panes[10];
    size_t pane_count;
    sulfur_pane *radio_panel;
    sulfur_pane *switch_panel;
    sulfur_ui_selection_group *required;
    sulfur_ui_selection_group *optional;
    sulfur_ui_radio_button *second;
    sulfur_ui_radio_button *extra;
    sulfur_ui_switch *animated;
    sulfur_ui_switch *immediate;
    sulfur_ui_modal *modal;
    sulfur_ui_control *actions[7];
    sulfur_ui_control *readout;
    sulfur_svg *icon;
    sulfur_status status;
    bool dark;
    bool resized;
} gallery;

enum { ACTION_THEME, ACTION_SELECT, ACTION_CLEAR, ACTION_MEMBER, ACTION_TOGGLE,
    ACTION_CONTROLLER, ACTION_MODAL };

static const char artwork[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='60' height='24' viewBox='0 0 60 24'>"
    "<g id='track'><rect x='1' y='1' width='58' height='22' rx='11' fill='#439c90'/>"
    "<path d='M8 12H52' stroke='#bdf4df' stroke-width='2'/></g>"
    "<g id='thumb'><circle cx='30' cy='12' r='11' fill='#f7c44f'/>"
    "<circle cx='30' cy='12' r='4' fill='#58313a'/></g>"
    "<g id='ring'><circle cx='30' cy='12' r='10' fill='#785aa5'/>"
    "<circle cx='30' cy='12' r='7' fill='#e0d4fa'/></g>"
    "<g id='mark'><path d='M30 1L41 12 30 23 19 12Z' fill='#42265f'/></g>"
    "<g id='icon'><path d='M30 1L41 12 30 23 19 12Z' fill='#568ccd'/></g></svg>";

static void keep(gallery *demo, sulfur_status status)
{
    if (demo->status == SULFUR_STATUS_SUCCESS) {
        demo->status = status;
    }
}

static void add_control(gallery *demo, sulfur_pane *pane, sulfur_ui_control *control, const char *label)
{
    keep(demo, sulfur_ui_control_set_text(control, label));
    keep(demo, sulfur_pane_insert_control(pane, control, sulfur_pane_child_count(pane),
        &(sulfur_layout_item){.shrink = 1}));
}

static sulfur_ui_control *add_button(gallery *demo, sulfur_pane *pane, const char *label, double heading_size)
{
    sulfur_ui_button *button = NULL;
    keep(demo, sulfur_ui_button_create(demo->ui, &button));
    sulfur_ui_control *control = sulfur_ui_button_control(button);
    add_control(demo, pane, control, label);
    if (heading_size > 0.0) {
        sulfur_ui_style style;
        sulfur_ui_style_init(&style, SULFUR_UI_STYLE_FLAT);
        style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
            .fields = SULFUR_UI_STYLE_FONT_SIZE | SULFUR_UI_STYLE_PADDING,
            .values = {.font_size = heading_size, .padding_x = 4, .padding_y = 4},
        };
        keep(demo, sulfur_ui_control_set_style(control, &style));
        keep(demo, sulfur_ui_control_set_accepts_input(control, false));
        keep(demo, sulfur_ui_control_set_hit_testable(control, false));
        keep(demo, sulfur_ui_control_set_alignment(control, SULFUR_UI_ALIGN_START, SULFUR_UI_ALIGN_CENTER));
    }
    return control;
}

static sulfur_pane *add_pane(gallery *demo, sulfur_pane *parent, sulfur_pane_layout layout,
    sulfur_layout_item item)
{
    sulfur_pane *pane = NULL;
    sulfur_status status = demo->window == NULL
        ? sulfur_pane_create_detached(&pane)
        : sulfur_pane_create(demo->window, &(sulfur_pane_configuration){.visible = true}, &pane);
    if (status == SULFUR_STATUS_SUCCESS && demo->window == NULL) {
        demo->owned_panes[demo->pane_count++] = pane;
    }
    keep(demo, status);
    keep(demo, sulfur_pane_set_layout(pane, &layout));
    keep(demo, sulfur_pane_insert_pane(parent, pane, sulfur_pane_child_count(parent), &item));
    return pane;
}

static sulfur_ui_radio_button *add_radio(gallery *demo, sulfur_pane *pane, sulfur_ui_selection_group *group,
    const char *label, sulfur_ui_indicator_placement placement)
{
    sulfur_ui_radio_button *radio = NULL;
    keep(demo, sulfur_ui_radio_button_create(demo->ui, &radio));
    sulfur_ui_control *control = sulfur_ui_radio_button_control(radio);
    add_control(demo, pane, control, label);
    keep(demo, sulfur_ui_control_set_indicator_placement(control, placement));
    keep(demo, sulfur_ui_radio_button_set_group(radio, group));
    return radio;
}

static sulfur_ui_switch *add_switch(gallery *demo, sulfur_pane *pane, const char *label, bool on)
{
    sulfur_ui_switch *toggle = NULL;
    keep(demo, sulfur_ui_switch_create(demo->ui, &toggle));
    add_control(demo, pane, sulfur_ui_switch_control(toggle), label);
    keep(demo, sulfur_ui_switch_set_value(toggle, on, false));
    return toggle;
}

static void style_panels(gallery *demo)
{
    sulfur_pane_appearance appearance = {
        .background = demo->dark ? (sulfur_graphics_color){0.10f, 0.13f, 0.17f, 1}
            : (sulfur_graphics_color){0.96f, 0.97f, 0.99f, 1},
        .border = demo->dark ? (sulfur_graphics_color){0.24f, 0.30f, 0.37f, 1}
            : (sulfur_graphics_color){0.76f, 0.80f, 0.85f, 1},
        .radius = 10.0, .opacity = 1.0f,
    };
    keep(demo, sulfur_pane_set_appearance(demo->radio_panel, &appearance));
    keep(demo, sulfur_pane_set_appearance(demo->switch_panel, &appearance));
    keep(demo, sulfur_ui_set_theme(demo->ui, demo->dark ? SULFUR_UI_THEME_DARK : SULFUR_UI_THEME_LIGHT));
    if (demo->modal != NULL) {
        keep(demo, sulfur_ui_modal_set_appearance(demo->modal, &(sulfur_ui_modal_appearance){
            .background = appearance.background, .border = appearance.border,
            .corner_radius = 10, .border_thickness = 1, .dim_background = true,
            .dim_color = {0, 0, 0, 0.35f},
        }));
    }
}

static void setup(gallery *demo)
{
    if (demo->window != NULL) {
        keep(demo, sulfur_window_get_default_pane(demo->window, &demo->root));
    } else {
        keep(demo, sulfur_pane_create_detached(&demo->root));
        if (demo->root != NULL) {
            demo->owned_panes[demo->pane_count++] = demo->root;
        }
    }
    keep(demo, sulfur_pane_set_layout(demo->root, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_STRETCH_X,
        .padding = {16, 12, 16, 12}, .gap = 8, .overflow = SULFUR_LAYOUT_SCROLL,
    }));
    const sulfur_pane_layout row = {
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 6, .line_gap = 6, .wrap = true,
    };
    sulfur_pane *actions = add_pane(demo, demo->root, row, (sulfur_layout_item){0});
    const char *labels[] = {NULL, "Choose Detail", "Clear optional", "Add / remove Draft",
        "Toggle both", "Controller step"};
    for (size_t i = 1U; i < sizeof labels / sizeof labels[0]; ++i) {
        demo->actions[i] = add_button(demo, actions, labels[i], 0.0);
    }
    keep(demo, sulfur_svg_load_memory(artwork, sizeof artwork - 1U, &demo->icon));
    add_button(demo, demo->root, "Connected buttons", 19.0);
    sulfur_pane *connected = add_pane(demo, demo->root, (sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 18, .line_gap = 8, .wrap = true,
    }, (sulfur_layout_item){0});
    sulfur_pane *views = add_pane(demo, connected, (sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .vertical = SULFUR_LAYOUT_STRETCH_Y,
    }, (sulfur_layout_item){0});
    sulfur_pane *options = add_pane(demo, connected, (sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .vertical = SULFUR_LAYOUT_STRETCH_Y, .gap = 3,
    }, (sulfur_layout_item){0});
    sulfur_pane *commands = add_pane(demo, connected, (sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_STRETCH_X,
    }, (sulfur_layout_item){0});
    keep(demo, sulfur_ui_pane_set_buttons_connected(views, true));
    keep(demo, sulfur_ui_pane_set_buttons_connected(options, true));
    keep(demo, sulfur_ui_pane_set_buttons_connected(commands, true));
    sulfur_ui_selection_group *view_group = NULL;
    keep(demo, sulfur_ui_selection_group_create(demo->ui, &view_group));
    keep(demo, sulfur_ui_selection_group_set_navigation(view_group, SULFUR_UI_SELECTION_ARROWS_HORIZONTAL, true));
    keep(demo, sulfur_ui_selection_group_add(view_group, add_button(demo, views, "List", 0.0)));
    sulfur_ui_control *grid = add_button(demo, views, "Grid", 0.0);
    keep(demo, sulfur_ui_selection_group_add(view_group, grid));
    keep(demo, sulfur_ui_control_set_svg_icon(grid, demo->icon, 15, 15));
    keep(demo, sulfur_ui_control_set_content_layout(grid, SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT));
    keep(demo, sulfur_ui_selection_group_add(view_group, add_button(demo, views, "Cards", 0.0)));
    const char *option_labels[] = {"Labels", "Guides"};
    for (size_t i = 0; i < sizeof option_labels / sizeof option_labels[0]; ++i) {
        sulfur_ui_button *toggle = NULL;
        keep(demo, sulfur_ui_button_create(demo->ui, &toggle));
        add_control(demo, options, sulfur_ui_button_control(toggle), option_labels[i]);
        keep(demo, sulfur_ui_button_set_toggle(toggle, true));
        keep(demo, sulfur_ui_button_set_selected(toggle, i == 0));
    }
    demo->actions[ACTION_THEME] = add_button(demo, commands, "Light / dark", 0.0);
    demo->actions[ACTION_MODAL] = add_button(demo, commands, "Open modal", 0.0);

    sulfur_pane *sections = add_pane(demo, demo->root, (sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .gap = 12, .vertical = SULFUR_LAYOUT_STRETCH_Y,
    }, (sulfur_layout_item){0});
    sulfur_pane_layout panel = {
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_STRETCH_X,
        .padding = {12, 8, 12, 8}, .border = {1, 1, 1, 1}, .gap = 3,
    };
    sulfur_layout_item split = {.width = {SULFUR_LAYOUT_SIZE_FILL, 1.0}};
    demo->radio_panel = add_pane(demo, sections, panel, split);
    demo->switch_panel = add_pane(demo, sections, panel, split);

    add_button(demo, demo->radio_panel, "Radio buttons", 20.0);
    add_button(demo, demo->radio_panel, "View mode (required)", 14.0);
    keep(demo, sulfur_ui_selection_group_create(demo->ui, &demo->required));
    keep(demo, sulfur_ui_selection_group_set_navigation(demo->required, SULFUR_UI_SELECTION_ARROWS_VERTICAL, true));
    add_radio(demo, demo->radio_panel, demo->required, "Overview", SULFUR_UI_INDICATOR_LEADING);
    demo->second = add_radio(demo, demo->radio_panel, demo->required, "Detail", SULFUR_UI_INDICATOR_TRAILING);
    sulfur_ui_radio_button *disabled = add_radio(demo, demo->radio_panel, demo->required,
        "Unavailable", SULFUR_UI_INDICATOR_LEADING);
    keep(demo, sulfur_ui_control_set_enabled(sulfur_ui_radio_button_control(disabled), false));
    demo->extra = add_radio(demo, demo->radio_panel, NULL, "Draft", SULFUR_UI_INDICATOR_LEADING);
    keep(demo, sulfur_ui_control_set_visible(sulfur_ui_radio_button_control(demo->extra), false));

    add_button(demo, demo->radio_panel, "Tint (optional)", 14.0);
    keep(demo, sulfur_ui_selection_group_create(demo->ui, &demo->optional));
    keep(demo, sulfur_ui_selection_group_set_policy(demo->optional, SULFUR_UI_SELECTION_OPTIONAL));
    keep(demo, sulfur_ui_selection_group_set_navigation(demo->optional, SULFUR_UI_SELECTION_ARROWS_HORIZONTAL, true));
    sulfur_pane *tint = add_pane(demo, demo->radio_panel, row, (sulfur_layout_item){0});
    add_radio(demo, tint, demo->optional, "Neutral", SULFUR_UI_INDICATOR_ABOVE);
    sulfur_ui_radio_button *custom = add_radio(demo, tint, demo->optional, "Violet", SULFUR_UI_INDICATOR_BELOW);
    sulfur_ui_control *custom_control = sulfur_ui_radio_button_control(custom);
    keep(demo, sulfur_ui_control_set_alignment(custom_control, SULFUR_UI_ALIGN_CENTER, SULFUR_UI_ALIGN_CENTER));
    keep(demo, sulfur_ui_control_set_svg_icon(custom_control, demo->icon, 15, 15));
    keep(demo, sulfur_ui_control_set_content_layout(custom_control, SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT));
    keep(demo, sulfur_ui_control_set_skin_svg(custom_control, &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_INDICATOR, .element_id = "ring", .sizing = SULFUR_UI_SKIN_CONTAIN,
    }, demo->icon));
    keep(demo, sulfur_ui_control_set_skin_svg(custom_control, &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_SELECTION_MARK, .selected = true, .element_id = "mark",
        .sizing = SULFUR_UI_SKIN_CONTAIN,
    }, demo->icon));

    add_button(demo, demo->switch_panel, "Switches", 20.0);
    demo->animated = add_switch(demo, demo->switch_panel, "Notifications · animated", false);
    demo->immediate = add_switch(demo, demo->switch_panel, "Sync · immediate", true);
    keep(demo, sulfur_ui_switch_set_transition_duration(demo->immediate, 0U));
    keep(demo, sulfur_ui_control_set_indicator_placement(sulfur_ui_switch_control(demo->immediate),
        SULFUR_UI_INDICATOR_TRAILING));
    sulfur_ui_switch *locked_on = add_switch(demo, demo->switch_panel, "Locked on", true);
    sulfur_ui_switch *locked_off = add_switch(demo, demo->switch_panel, "Locked off", false);
    keep(demo, sulfur_ui_control_set_enabled(sulfur_ui_switch_control(locked_on), false));
    keep(demo, sulfur_ui_control_set_enabled(sulfur_ui_switch_control(locked_off), false));
    sulfur_ui_switch *telemetry = add_switch(demo, demo->switch_panel, "Telemetry · custom SVG", false);
    sulfur_ui_control *telemetry_control = sulfur_ui_switch_control(telemetry);
    keep(demo, sulfur_ui_switch_set_geometry(telemetry, &(sulfur_ui_switch_geometry){
        .track_width = 88, .track_height = 28, .track_radius = 14, .track_border_width = 1,
        .thumb_width = 23, .thumb_height = 23, .thumb_radius = 11.5, .thumb_spacing = 1, .gap = 6,
    }));
    keep(demo, sulfur_ui_switch_set_track_text(telemetry, "OFF", "ON"));
    keep(demo, sulfur_ui_control_set_indicator_placement(telemetry_control, SULFUR_UI_INDICATOR_ABOVE));
    keep(demo, sulfur_ui_control_set_svg_icon(telemetry_control, demo->icon, 15, 15));
    keep(demo, sulfur_ui_control_set_alignment(telemetry_control, SULFUR_UI_ALIGN_CENTER, SULFUR_UI_ALIGN_CENTER));
    keep(demo, sulfur_ui_control_set_content_layout(telemetry_control, SULFUR_UI_CONTENT_IMAGE_BEFORE_TEXT));
    keep(demo, sulfur_ui_control_set_skin_svg(telemetry_control, &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_TRACK, .selected = true, .element_id = "track",
    }, demo->icon));
    keep(demo, sulfur_ui_control_set_skin_svg(telemetry_control, &(sulfur_ui_artwork){
        .layer = SULFUR_UI_ARTWORK_THUMB, .element_id = "thumb", .sizing = SULFUR_UI_SKIN_COVER,
    }, demo->icon));
    add_button(demo, demo->root, "Tab moves between controls. Arrows move within a selection group. Space activates.", 13.0);
    demo->readout = add_button(demo, demo->root, "Waiting for a selection or switch change", 13.0);

    sulfur_pane *modal_pane = NULL;
    sulfur_ui_selection_group *modal_group = NULL;
    keep(demo, sulfur_ui_modal_create(demo->ui, &demo->modal));
    keep(demo, sulfur_ui_modal_get_pane(demo->modal, &modal_pane));
    keep(demo, sulfur_ui_modal_set_centered(demo->modal));
    keep(demo, sulfur_ui_modal_set_blocking(demo->modal, true));
    keep(demo, sulfur_ui_modal_set_content_size(demo->modal, true));
    keep(demo, sulfur_pane_set_layout(modal_pane, &panel));
    keep(demo, sulfur_ui_selection_group_create(demo->ui, &modal_group));
    add_radio(demo, modal_pane, modal_group, "Quiet profile", SULFUR_UI_INDICATOR_LEADING);
    add_radio(demo, modal_pane, modal_group, "Full profile", SULFUR_UI_INDICATOR_LEADING);
    add_switch(demo, modal_pane, "Allow alerts", false);
    style_panels(demo);
}

static sulfur_event_flow command(const void *payload, void *user)
{
    gallery *demo = user;
    const sulfur_ui_event *event = payload;
    if (event->kind != SULFUR_UI_ACTIVATED) {
        return SULFUR_EVENT_CONTINUE;
    }
    size_t action = 0U;
    while (action < sizeof demo->actions / sizeof demo->actions[0] &&
        sulfur_ui_control_id(demo->actions[action]) != event->control_id) {
        ++action;
    }
    switch (action) {
    case ACTION_THEME:
        demo->dark = !demo->dark;
        style_panels(demo);
        break;
    case ACTION_SELECT:
        keep(demo, sulfur_ui_radio_button_set_selected(demo->second, true, true));
        break;
    case ACTION_CLEAR:
        keep(demo, sulfur_ui_selection_group_clear(demo->optional, true));
        break;
    case ACTION_MEMBER: {
        bool joining = sulfur_ui_radio_button_get_group(demo->extra) == NULL;
        keep(demo, sulfur_ui_control_set_visible(sulfur_ui_radio_button_control(demo->extra), joining));
        keep(demo, sulfur_ui_radio_button_set_group(demo->extra, joining ? demo->required : NULL));
        break;
    }
    case ACTION_TOGGLE:
        keep(demo, sulfur_ui_switch_toggle(demo->animated));
        keep(demo, sulfur_ui_switch_toggle(demo->immediate));
        break;
    case ACTION_CONTROLLER: {
        keep(demo, sulfur_ui_focus_control(demo->ui, sulfur_ui_radio_button_control(demo->second), true));
        sulfur_input_event step = {.kind = SULFUR_INPUT_BUTTON_PRESSED, .device_id = demo->controller,
            .window_id = demo->window_id, .value = 1.0, .monotonic_ns = event->monotonic_ns};
        keep(demo, sulfur_input_publish(demo->input, &step));
        step.kind = SULFUR_INPUT_BUTTON_RELEASED;
        step.value = 0.0;
        keep(demo, sulfur_input_publish(demo->input, &step));
        break;
    }
    case ACTION_MODAL:
        keep(demo, sulfur_ui_modal_open(demo->modal));
        break;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow selection_changed(const void *payload, void *user)
{
    gallery *demo = user;
    const sulfur_ui_selection_event *event = payload;
    char line[128];
    if (event->selected_member_id != 0U) {
        (void)snprintf(line, sizeof line, "Group %" PRIu64 " selected control %" PRIu64,
            event->group_id, event->selected_member_id);
    } else {
        (void)snprintf(line, sizeof line, "Group %" PRIu64 " cleared", event->group_id);
    }
    keep(demo, sulfur_ui_control_set_text(demo->readout, line));
    puts(line);
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow switch_changed(const void *payload, void *user)
{
    gallery *demo = user;
    const sulfur_ui_switch_event *event = payload;
    char line[128];
    (void)snprintf(line, sizeof line, "Switch %" PRIu64 " turned %s",
        event->control_id, event->value ? "on" : "off");
    keep(demo, sulfur_ui_control_set_text(demo->readout, line));
    puts(line);
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_event_flow configured(const void *payload, void *user)
{
    gallery *demo = user;
    const sulfur_window_event *event = payload;
    if (event->kind == SULFUR_WINDOW_CONFIGURED) {
        demo->resized = true;
    }
    return SULFUR_EVENT_CONTINUE;
}

static sulfur_status frame(gallery *demo, sulfur_graphics_target *target, sulfur_window_information info)
{
    sulfur_status status = demo->window != NULL ? sulfur_window_frame_begin(demo->window, &target)
        : sulfur_graphics_begin(target, info.logical_width, info.logical_height, 1U);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_graphics_color backdrop = demo->dark ? (sulfur_graphics_color){0.05f, 0.07f, 0.10f, 1}
        : (sulfur_graphics_color){0.87f, 0.91f, 0.95f, 1};
    if (demo->window != NULL) {
        keep(demo, sulfur_pane_set_appearance(demo->root, &(sulfur_pane_appearance){
            .background = backdrop, .opacity = 1}));
        keep(demo, sulfur_ui_render_pane(demo->ui, demo->root, NULL, NULL, NULL));
        keep(demo, sulfur_window_frame_end(demo->window));
        return demo->status;
    }
    /* An offscreen target has no pane to reuse, so the headless check draws by hand. */
    keep(demo, sulfur_graphics_set_orthographic(target, 0, (float)info.logical_width, 0, (float)info.logical_height));
    keep(demo, sulfur_graphics_clear(target, backdrop));
    keep(demo, sulfur_pane_draw_background(demo->radio_panel, target));
    keep(demo, sulfur_pane_draw_background(demo->switch_panel, target));
    keep(demo, sulfur_ui_render(demo->ui, target, info.display_scale));
    keep(demo, sulfur_graphics_end(target));
    return demo->status;
}

static sulfur_status headless_frames(gallery *demo, sulfur_graphics_target *target, sulfur_window_information info)
{
    keep(demo, sulfur_ui_set_animations_enabled(demo->ui, false));
    keep(demo, sulfur_pane_arrange(demo->root, (sulfur_layout_rect){0, 0, demo_width, demo_height}));
    keep(demo, sulfur_ui_focus_next(demo->ui, false));
    if (demo->status == SULFUR_STATUS_SUCCESS) {
        keep(demo, frame(demo, target, info));
    }
    demo->dark = true;
    style_panels(demo);
    keep(demo, sulfur_ui_modal_open(demo->modal));
    keep(demo, sulfur_ui_switch_toggle(demo->animated));
    if (demo->status == SULFUR_STATUS_SUCCESS) {
        keep(demo, frame(demo, target, info));
    }
    size_t bytes = (size_t)demo_width * demo_height * 4U;
    uint8_t *pixels = malloc(bytes);
    if (demo->status == SULFUR_STATUS_SUCCESS) {
        keep(demo, pixels == NULL ? SULFUR_STATUS_ALLOCATION_FAILED
            : sulfur_graphics_target_read_rgba8(target, pixels, bytes));
    }
    if (demo->status == SULFUR_STATUS_SUCCESS &&
        memcmp(pixels, pixels + ((demo_height / 2) * demo_width + demo_width / 2) * 4, 3U) == 0) {
        keep(demo, SULFUR_STATUS_INITIALIZATION_FAILED);
    }
    free(pixels);
    return demo->status;
}

int main(int argc, char **argv)
{
    bool headless = argc >= 2 && strcmp(argv[1], "--headless") == 0;
    uint32_t frames = 0U;
    if (headless) {
        --argc;
        ++argv;
    }
    if (!sulfur_example_frame_options(argc, argv, &frames)) {
        fputs("Usage: selection_controls [--headless | --frames N]\n", stderr);
        return 2;
    }
    gallery demo = {.resized = true};
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_window_information info = {.logical_width = demo_width, .logical_height = demo_height, .display_scale = 1};
    keep(&demo, sulfur_event_context_create(NULL, &events));
    keep(&demo, sulfur_event_loop_create(events, NULL, &loop));
    keep(&demo, sulfur_input_context_create(&demo.input));
    keep(&demo, sulfur_input_backend_initialize(demo.input, SULFUR_INPUT_BACKEND_APPLICATION));
    if (headless) {
        keep(&demo, sulfur_input_attach_event_loop(demo.input, loop));
        keep(&demo, sulfur_graphics_context_create(&graphics));
        keep(&demo, sulfur_graphics_offscreen_target_create(graphics, demo_width, demo_height, &target));
    } else {
        keep(&demo, sulfur_window_context_create(&windows));
        keep(&demo, sulfur_window_attach_event_loop(windows, loop));
        keep(&demo, sulfur_window_attach_input(windows, demo.input));
        sulfur_window_configuration config;
        sulfur_window_configuration_default(&config);
        config.title = "Sulfur Selection Controls";
        config.width = demo_width;
        config.height = demo_height;
        config.min_width = 640;
        config.min_height = 340;
        keep(&demo, sulfur_window_create(windows, &config, &demo.window));
        keep(&demo, sulfur_window_get_information(demo.window, &info));
        keep(&demo, sulfur_window_context_get_graphics(windows, &graphics));
    }
    keep(&demo, sulfur_input_device_register(demo.input, &(sulfur_input_device_information){
        .backend = SULFUR_INPUT_BACKEND_APPLICATION, .classification = SULFUR_INPUT_CLASS_CONTROLLER,
        .name = "Gallery controller", .virtual_device = true,
    }, &(sulfur_input_control){.kind = SULFUR_INPUT_CONTROL_BUTTON, .native_code = BTN_DPAD_RIGHT}, 1, &demo.controller));
    demo.window_id = info.id;
    keep(&demo, sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .loop = loop, .graphics = graphics, .input = demo.input, .context_id = 1U,
        .window_id = info.id, .width = info.logical_width, .height = info.logical_height,
        .bindings = {.controller_activate = BTN_SOUTH, .controller_next = BTN_TR,
            .controller_previous = BTN_TL},
    }, &demo.ui));
    if (demo.status == SULFUR_STATUS_SUCCESS) {
        setup(&demo);
    }
    sulfur_event_subscription subscription;
    keep(&demo, sulfur_event_on(events, &sulfur_ui_event_type, 0, command, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_selection_event_type, 0, selection_changed, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_ui_switch_event_type, 0, switch_changed, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_window_event_type, 0, configured, &demo, &subscription));
    if (headless && demo.status == SULFUR_STATUS_SUCCESS) {
        keep(&demo, headless_frames(&demo, target, info));
    }
    uint32_t rendered = 0U;
    while (!headless && demo.status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(demo.window)) {
        keep(&demo, sulfur_window_get_information(demo.window, &info));
        if (demo.status == SULFUR_STATUS_SUCCESS && !info.minimized &&
            (frames != 0U || demo.resized || sulfur_ui_is_dirty(demo.ui))) {
            if (demo.resized) {
                keep(&demo, sulfur_ui_set_region(demo.ui, info.id, 0, 0, info.logical_width, info.logical_height));
                demo.resized = false;
            }
            if (demo.status == SULFUR_STATUS_SUCCESS) {
                keep(&demo, frame(&demo, NULL, info));
            }
            if (++rendered == frames) {
                break;
            }
        }
        keep(&demo, frames != 0U && !info.minimized ? sulfur_event_loop_poll(loop) : sulfur_event_loop_wait(loop));
        for (size_t pass = 0U; pass < 3U && demo.status == SULFUR_STATUS_SUCCESS; ++pass) {
            keep(&demo, sulfur_event_loop_dispatch(loop, 0U, NULL));
        }
        keep(&demo, sulfur_ui_last_error(demo.ui));
    }
    sulfur_ui_context_destroy(demo.ui);
    sulfur_svg_destroy(demo.icon);
    for (size_t i = demo.pane_count; i > 0U; --i) {
        sulfur_pane_destroy(demo.owned_panes[i - 1U]);
    }
    if (headless) {
        sulfur_graphics_target_destroy(target);
        if (graphics != NULL) {
            keep(&demo, sulfur_graphics_context_destroy(graphics));
        }
    } else if (windows != NULL) {
        keep(&demo, sulfur_window_context_destroy_checked(windows));
    }
    sulfur_input_context_destroy(demo.input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (demo.status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Selection controls failed: %s\n", sulfur_status_string(demo.status));
        return 1;
    }
    printf("Selection controls rendered %u %s frames\n", headless ? 2U : rendered, headless ? "offscreen" : "window");
    return 0;
}
