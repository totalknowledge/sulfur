#include "tests/integration/visual_example.h"

#include <sulfur/ui.h>

#include "input/input_codes.h"
#include <stdio.h>

enum { width = 950, height = 390 };

typedef struct gallery {
    sulfur_window *window;
    sulfur_ui_context *ui;
    sulfur_pane *root, *column, *editors;
    sulfur_ui_text_field *editor;
    sulfur_ui_dropdown *menu;
    sulfur_ui_dropdown *select;
    sulfur_ui_dropdown *search;
    sulfur_ui_dropdown *edge;
    sulfur_ui_control *readout;
    sulfur_svg *icon;
    sulfur_svg *frame_art;
    sulfur_status status;
    bool resized;
} gallery;

static const char icon_svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='18' height='18'>"
    "<path d='M9 1L17 9 9 17 1 9Z' fill='#2c74ba'/><circle cx='9' cy='9' r='3' fill='#fff'/></svg>";

static const char popup_svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='180' height='120'>"
    "<rect x='1' y='1' width='178' height='118' rx='7' fill='#243b55' stroke='#5e9bd1' stroke-width='2'/></svg>";

static const sulfur_graphics_color backdrop = {0.16f, 0.20f, 0.26f, 1.0f};

static void keep(gallery *demo, sulfur_status status)
{
    if (demo->status == SULFUR_STATUS_SUCCESS) {
        demo->status = status;
    }
}

static void insert(gallery *demo, sulfur_ui_control *control, sulfur_layout_size item_width)
{
    keep(demo, sulfur_pane_insert_control(demo->column, control, sulfur_pane_child_count(demo->column),
        &(sulfur_layout_item){.width = item_width}));
}

static sulfur_ui_control *label(gallery *demo, const char *text, double font_size)
{
    sulfur_ui_button *button = NULL;
    keep(demo, sulfur_ui_button_create(demo->ui, &button));
    sulfur_ui_control *control = sulfur_ui_button_control(button);
    sulfur_ui_style style;
    sulfur_ui_style_init(&style, SULFUR_UI_STYLE_FLAT);
    style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
        .fields = SULFUR_UI_STYLE_FONT_SIZE | SULFUR_UI_STYLE_PADDING,
        .values = {.font_size = font_size, .padding_x = 0, .padding_y = 2},
    };
    keep(demo, sulfur_ui_control_set_style(control, &style));
    keep(demo, sulfur_ui_control_set_alignment(control, SULFUR_UI_ALIGN_START, SULFUR_UI_ALIGN_CENTER));
    keep(demo, sulfur_ui_control_set_accepts_input(control, false));
    keep(demo, sulfur_ui_control_set_hit_testable(control, false));
    keep(demo, sulfur_ui_control_set_text(control, text));
    insert(demo, control, (sulfur_layout_size){0});
    return control;
}

static sulfur_pane *column(gallery *demo)
{
    sulfur_pane *pane = NULL;
    keep(demo, demo->window == NULL ? sulfur_pane_create_detached(&pane) : sulfur_pane_create(demo->window, NULL, &pane));
    keep(demo, sulfur_pane_set_layout(pane, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 4, .overflow = SULFUR_LAYOUT_SCROLL,
    }));
    keep(demo, sulfur_pane_insert_pane(demo->root, pane, sulfur_pane_child_count(demo->root), &(sulfur_layout_item){
        .width = {SULFUR_LAYOUT_SIZE_FILL, 1}, .height = {SULFUR_LAYOUT_SIZE_FILL, 1},
    }));
    return pane;
}

static sulfur_ui_text_field *editor(gallery *demo, const sulfur_ui_text_field_configuration *config,
    const char *text, double height)
{
    sulfur_ui_text_field *field = NULL;
    keep(demo, sulfur_ui_text_field_create(demo->ui, &field));
    keep(demo, sulfur_ui_text_field_configure(field, config));
    keep(demo, sulfur_ui_text_field_set_text(field, text));
    sulfur_ui_control *control = sulfur_ui_text_field_control(field);
    keep(demo, sulfur_ui_control_set_alignment(control, SULFUR_UI_ALIGN_START,
        config->multiline ? SULFUR_UI_ALIGN_START : SULFUR_UI_ALIGN_CENTER));
    keep(demo, sulfur_pane_insert_control(demo->editors, control, sulfur_pane_child_count(demo->editors),
        &(sulfur_layout_item){.width = {SULFUR_LAYOUT_SIZE_FILL, 1},
            .height = {height > 0 ? SULFUR_LAYOUT_SIZE_FIXED : SULFUR_LAYOUT_SIZE_CONTENT, height}}));
    return field;
}

static void setup(gallery *demo)
{
    const sulfur_layout_size field_width = {SULFUR_LAYOUT_SIZE_FIXED, 238};
    keep(demo, demo->window == NULL ? sulfur_pane_create_detached(&demo->root)
        : sulfur_window_get_default_pane(demo->window, &demo->root));
    keep(demo, sulfur_pane_set_appearance(demo->root, &(sulfur_pane_appearance){.background = backdrop, .opacity = 1}));
    keep(demo, sulfur_pane_set_layout(demo->root, &(sulfur_pane_layout){
        .mode = SULFUR_PANE_LAYOUT_ROW, .padding = {24, 18, 24, 18}, .gap = 20,
        .overflow = SULFUR_LAYOUT_CLIP,
    }));
    sulfur_pane *dropdowns = column(demo);
    demo->column = dropdowns;
    demo->editors = column(demo);
    keep(demo, sulfur_svg_load_memory(icon_svg, sizeof icon_svg - 1U, &demo->icon));
    keep(demo, sulfur_svg_load_memory(popup_svg, sizeof popup_svg - 1U, &demo->frame_art));
    label(demo, "Dropdown controls", 25);
    label(demo, "Menu · actions and nested items", 14);
    keep(demo, sulfur_ui_dropdown_create(demo->ui, SULFUR_UI_DROPDOWN_MENU, "File actions", &demo->menu));
    insert(demo, sulfur_ui_dropdown_control(demo->menu), field_width);
    const sulfur_ui_dropdown_item commands[] = {
        {.id = 1, .label = "Export…", .shortcut = "Ctrl+E", .icon = demo->icon},
        {.id = 2, .parent_id = 1, .label = "Portable Network Graphics", .value = 100},
        {.id = 3, .parent_id = 1, .label = "Scalable Vector Graphics", .value = 101, .icon = demo->icon},
        {.id = 4, .flags = SULFUR_UI_DROPDOWN_ITEM_SEPARATOR},
        {.id = 5, .label = "Show guides", .flags = SULFUR_UI_DROPDOWN_ITEM_CHECKED |
            SULFUR_UI_DROPDOWN_ITEM_KEEP_OPEN},
        {.id = 6, .label = "Save", .shortcut = "Ctrl+S", .flags = SULFUR_UI_DROPDOWN_ITEM_DISABLED},
    };
    keep(demo, sulfur_ui_dropdown_set_items(demo->menu, commands, sizeof commands / sizeof commands[0]));
    keep(demo, sulfur_ui_dropdown_set_popup_svg(demo->menu, demo->frame_art,
        SULFUR_UI_SKIN_NINE_SLICE, (sulfur_ui_insets){8, 8, 8, 8}));
    keep(demo, sulfur_ui_control_set_skin_svg(sulfur_ui_dropdown_item_control(demo->menu, 1U),
        &(sulfur_ui_artwork){.layer = SULFUR_UI_ARTWORK_INDICATOR, .sizing = SULFUR_UI_SKIN_CONTAIN}, demo->icon));
    label(demo, "Select · scroll for more profiles", 14);
    keep(demo, sulfur_ui_dropdown_create(demo->ui, SULFUR_UI_DROPDOWN_SELECT, "Choose a profile", &demo->select));
    insert(demo, sulfur_ui_dropdown_control(demo->select), field_width);
    const sulfur_ui_dropdown_item profiles[] = {
        {.id = 1, .label = "Balanced", .value = 21, .icon = demo->icon},
        {.id = 2, .label = "Low power", .value = 22},
        {.id = 3, .label = "Quiet", .value = 27},
        {.id = 4, .label = "High contrast", .value = 33},
        {.id = 5, .label = "High throughput", .value = 41},
        {.id = 6, .label = "Diagnostics", .value = 52},
        {.id = 7, .label = "Offline", .value = 63},
    };
    keep(demo, sulfur_ui_dropdown_set_allow_empty(demo->select, true));
    keep(demo, sulfur_ui_dropdown_set_items(demo->select, profiles, sizeof profiles / sizeof profiles[0]));
    keep(demo, sulfur_ui_dropdown_set_popup_height(demo->select, 126));
    label(demo, "Typeahead · try “zu” or “bern”", 14);
    keep(demo, sulfur_ui_dropdown_create(demo->ui, SULFUR_UI_DROPDOWN_TYPEAHEAD, "Search for a city", &demo->search));
    insert(demo, sulfur_ui_dropdown_control(demo->search), field_width);
    const sulfur_ui_dropdown_item cities[] = {
        {.id = 1, .label = "Basel"}, {.id = 2, .label = "Bern"}, {.id = 3, .label = "Geneva"},
        {.id = 4, .label = "Lausanne"}, {.id = 5, .label = "Luzern"}, {.id = 6, .label = "Zug"},
        {.id = 7, .label = "Zürich", .icon = demo->icon},
    };
    keep(demo, sulfur_ui_dropdown_set_items(demo->search, cities, sizeof cities / sizeof cities[0]));
    keep(demo, sulfur_ui_dropdown_set_popup_height(demo->search, 115));
    keep(demo, sulfur_ui_dropdown_set_allow_custom(demo->search, true));
    label(demo, "Constrained placement · the popup can open above", 14);
    keep(demo, sulfur_ui_dropdown_create(demo->ui, SULFUR_UI_DROPDOWN_SELECT, "Edge placement", &demo->edge));
    insert(demo, sulfur_ui_dropdown_control(demo->edge), field_width);
    keep(demo, sulfur_ui_dropdown_set_items(demo->edge, profiles, sizeof profiles / sizeof profiles[0]));
    label(demo, "Up / Down navigate. Right opens a submenu. Enter commits. Escape closes.", 13);
    demo->readout = label(demo, "Choose an action or value", 14);
    demo->column = demo->editors;
    label(demo, "Text input", 25);
    (void)editor(demo, &(sulfur_ui_text_field_configuration){.placeholder = "Single line · Enter submits"}, "", 0);
    label(demo, "Wrapped notes · grows with content", 14);
    demo->editor = editor(demo, &(sulfur_ui_text_field_configuration){
        .multiline = true, .min_lines = 2, .max_lines = 5, .placeholder = "Write a note",
    }, "Zürich · café\nTry Enter, Shift+arrows, Ctrl+C/V and your input method.", 0);
    label(demo, "Fixed height · scrolls in both directions", 14);
    sulfur_ui_text_field *fixed = editor(demo, &(sulfur_ui_text_field_configuration){
        .multiline = true, .wrap = SULFUR_UI_TEXT_WRAP_NONE, .insert_tab = true,
    }, "First line\nSecond line — this text stays on one long line when the window gets narrower.\nThird line\nFourth line\nFifth line", 77);
    keep(demo, sulfur_ui_control_set_skin_svg(sulfur_ui_text_field_control(fixed),
        &(sulfur_ui_artwork){.layer = SULFUR_UI_ARTWORK_BACKGROUND, .sizing = SULFUR_UI_SKIN_NINE_SLICE,
            .nine_slice = {8, 8, 8, 8}}, demo->frame_art));
    label(demo, "Read-only · selection and copy still work", 14);
    (void)editor(demo, &(sulfur_ui_text_field_configuration){.multiline = true, .read_only = true,
        .wrap = SULFUR_UI_TEXT_WRAP_CHARACTER}, "Status: ready\n確認 · café", 54);

}

static sulfur_event_flow report(const void *payload, void *user)
{
    gallery *demo = user;
    const sulfur_ui_dropdown_event *event = payload;
    if (event->kind == SULFUR_UI_DROPDOWN_REQUEST_ITEMS) {
        return SULFUR_EVENT_CONTINUE;
    }
    char line[120];
    (void)snprintf(line, sizeof line, "%s: %s", event->kind == SULFUR_UI_DROPDOWN_ACTION ? "Action" : "Selected",
        event->choice.label == NULL ? "None" : event->choice.label);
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
    sulfur_status status = demo->window == NULL ? sulfur_graphics_begin(target, width, height, 1U)
        : sulfur_window_frame_begin(demo->window, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (demo->window != NULL) {
        keep(demo, sulfur_ui_render_pane(demo->ui, demo->root, NULL, NULL, NULL));
        keep(demo, sulfur_window_frame_end(demo->window));
        return demo->status;
    }
    /* An offscreen target has no pane to reuse, so the headless check draws by hand. */
    keep(demo, sulfur_graphics_clear(target, backdrop));
    keep(demo, sulfur_ui_render(demo->ui, target, info.display_scale));
    keep(demo, sulfur_graphics_end(target));
    return demo->status;
}

static void headless(gallery *demo, sulfur_graphics_target *target, sulfur_window_information info)
{
    keep(demo, sulfur_pane_arrange(demo->root, (sulfur_layout_rect){0, 0, width, height}));
    keep(demo, sulfur_ui_dropdown_open(demo->menu));
    bool handled;
    keep(demo, sulfur_ui_handle_input(demo->ui, &(sulfur_input_event){
        .kind = SULFUR_INPUT_KEY_PRESSED, .control_index = KEY_RIGHT}, &handled));
    if (demo->status == SULFUR_STATUS_SUCCESS) {
        keep(demo, frame(demo, target, info));
    }
    keep(demo, sulfur_ui_dropdown_close(demo->menu));
    keep(demo, sulfur_ui_dropdown_open(demo->edge));
    sulfur_ui_rect popup;
    sulfur_ui_rect trigger;
    keep(demo, sulfur_ui_dropdown_get_popup_bounds(demo->edge, &popup));
    keep(demo, sulfur_ui_control_get_bounds(sulfur_ui_dropdown_control(demo->edge), &trigger));
    if (demo->status == SULFUR_STATUS_SUCCESS && popup.y + popup.height > trigger.y) {
        keep(demo, SULFUR_STATUS_INITIALIZATION_FAILED);
    }
    keep(demo, sulfur_ui_dropdown_close(demo->edge));
    keep(demo, sulfur_ui_dropdown_set_query(demo->search, "ZÜ"));
    if (demo->status == SULFUR_STATUS_SUCCESS) {
        keep(demo, frame(demo, target, info));
    }
    keep(demo, sulfur_ui_dropdown_get_popup_bounds(demo->search, &popup));
    size_t bytes = (size_t)width * height * 4U;
    uint8_t *pixels = malloc(bytes);
    if (demo->status == SULFUR_STATUS_SUCCESS) {
        keep(demo, pixels == NULL ? SULFUR_STATUS_ALLOCATION_FAILED
            : sulfur_graphics_target_read_rgba8(target, pixels, bytes));
    }
    if (demo->status == SULFUR_STATUS_SUCCESS) {
        size_t index = ((size_t)(popup.y + popup.height / 2.0) * width + (size_t)(popup.x + popup.width - 12.0)) * 4U;
        if (memcmp(pixels, pixels + index, 3U) == 0) {
            keep(demo, SULFUR_STATUS_INITIALIZATION_FAILED);
        }
    }
    free(pixels);
}

int main(int argc, char **argv)
{
    bool offscreen = argc > 1 && strcmp(argv[1], "--headless") == 0;
    if (offscreen) {
        --argc;
        ++argv;
    }
    uint32_t limit = 0;
    if (!sulfur_example_frame_options(argc, argv, &limit)) {
        fputs("Usage: dropdowns [--headless] [--frames N]\n", stderr);
        return 2;
    }
    gallery demo = {.resized = true};
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_window_information info = {.logical_width = width, .logical_height = height, .display_scale = 1.0};
    keep(&demo, sulfur_event_context_create(NULL, &events));
    keep(&demo, sulfur_event_loop_create(events, NULL, &loop));
    if (offscreen) {
        keep(&demo, sulfur_graphics_context_create(&graphics));
        keep(&demo, sulfur_graphics_offscreen_target_create(graphics, width, height, &target));
    } else {
        keep(&demo, sulfur_input_context_create(&input));
        keep(&demo, sulfur_window_context_create(&windows));
        keep(&demo, sulfur_window_attach_event_loop(windows, loop));
        keep(&demo, sulfur_window_attach_input(windows, input));
        sulfur_window_configuration config;
        sulfur_window_configuration_default(&config);
        config.title = "Sulfur Dropdowns and Text Input";
        config.width = width;
        config.height = height;
        config.min_height = 325;
        config.min_width = 510;
        keep(&demo, sulfur_window_create(windows, &config, &demo.window));
        keep(&demo, sulfur_window_get_information(demo.window, &info));
        keep(&demo, sulfur_window_context_get_graphics(windows, &graphics));
    }
    keep(&demo, sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .loop = loop, .input = input, .graphics = graphics, .context_id = 1,
        .window_id = info.id, .width = info.logical_width, .height = info.logical_height,
        .bindings = {.controller_activate = BTN_SOUTH, .controller_next = BTN_DPAD_DOWN,
            .controller_previous = BTN_DPAD_UP},
    }, &demo.ui));
    if (demo.status == SULFUR_STATUS_SUCCESS) {
        keep(&demo, sulfur_ui_set_theme(demo.ui, SULFUR_UI_THEME_DARK));
        setup(&demo);
    }
    sulfur_event_subscription subscription;
    keep(&demo, sulfur_event_on(events, &sulfur_ui_dropdown_event_type, 0, report, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_window_event_type, 0, configured, &demo, &subscription));
    if (offscreen && demo.status == SULFUR_STATUS_SUCCESS) {
        headless(&demo, target, info);
    }
    uint32_t frames = 0;
    while (!offscreen && demo.status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(demo.window)) {
        keep(&demo, sulfur_window_get_information(demo.window, &info));
        if (!info.minimized && (limit != 0U || demo.resized || sulfur_ui_is_dirty(demo.ui))) {
            if (demo.resized) {
                keep(&demo, sulfur_ui_set_region(demo.ui, info.id, 0, 0, info.logical_width, info.logical_height));
                demo.resized = false;
            }
            keep(&demo, frame(&demo, NULL, info));
            if (++frames == limit) {
                break;
            }
        }
        keep(&demo, limit != 0U && !info.minimized ? sulfur_event_loop_poll(loop) : sulfur_event_loop_wait(loop));
        keep(&demo, sulfur_event_loop_dispatch(loop, 0, NULL));
        keep(&demo, sulfur_event_loop_dispatch(loop, 0, NULL));
        keep(&demo, sulfur_ui_last_error(demo.ui));
    }
    sulfur_ui_context_destroy(demo.ui);
    sulfur_svg_destroy(demo.frame_art);
    sulfur_svg_destroy(demo.icon);
    if (offscreen) {
        sulfur_pane *dropdowns = NULL;
        sulfur_pane_child child;
        if (sulfur_pane_get_child(demo.root, 0, &child) == SULFUR_STATUS_SUCCESS) {
            dropdowns = child.pane;
        }
        sulfur_pane_destroy(demo.root);
        sulfur_pane_destroy(dropdowns);
        sulfur_pane_destroy(demo.editors);
        sulfur_graphics_target_destroy(target);
        if (graphics != NULL) {
            keep(&demo, sulfur_graphics_context_destroy(graphics));
        }
    } else {
        keep(&demo, sulfur_window_context_destroy_checked(windows));
    }
    sulfur_input_context_destroy(input);
    sulfur_event_loop_destroy(loop);
    sulfur_event_context_destroy(events);
    if (demo.status != SULFUR_STATUS_SUCCESS) {
        fprintf(stderr, "Dropdowns failed: %s\n", sulfur_status_string(demo.status));
        return 1;
    }
    printf("Dropdowns rendered %u %s frames\n", offscreen ? 2U : frames, offscreen ? "offscreen" : "window");
    return 0;
}
