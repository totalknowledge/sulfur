#include "tests/integration/visual_example.h"

#include <sulfur/ui.h>

#include <stdio.h>

enum { width = 780, height = 520 };

typedef struct gallery {
    sulfur_window *window;
    sulfur_ui_context *ui;
    sulfur_pane *root;
    sulfur_pane *panes[12];
    size_t count;
    sulfur_pane *plot;
    sulfur_pane *samples;
    sulfur_pane *notes;
    sulfur_ui_tabs *outer_tabs;
    sulfur_ui_tabs *inner_tabs;
    sulfur_ui_splitter *horizontal;
    sulfur_ui_splitter *vertical;
    sulfur_ui_control *footer;
    sulfur_svg *artwork;
    sulfur_status status;
    bool resized;
} gallery;

static const char artwork_svg[] =
    "<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16'>"
    "<rect width='16' height='16' rx='4' fill='#2a92ab'/>"
    "<path d='M4 6h8M4 10h8' stroke='#d7f4fb' stroke-width='1.5'/></svg>";

static const sulfur_graphics_color backdrop = {0.08f, 0.12f, 0.16f, 1};

static void keep(gallery *demo, sulfur_status status)
{
    if (demo->status == SULFUR_STATUS_SUCCESS) {
        demo->status = status;
    }
}

static sulfur_pane *new_pane(gallery *demo, sulfur_pane_layout layout, sulfur_graphics_color color)
{
    sulfur_pane *pane = NULL;
    keep(demo, demo->window == NULL ? sulfur_pane_create_detached(&pane)
        : sulfur_pane_create(demo->window, &(sulfur_pane_configuration){.visible = true}, &pane));
    if (pane != NULL) {
        demo->panes[demo->count++] = pane;
    }
    keep(demo, sulfur_pane_set_layout(pane, &layout));
    if (color.alpha > 0) {
        keep(demo, sulfur_pane_set_appearance(pane, &(sulfur_pane_appearance){
            .background = color, .border = {0.30f, 0.38f, 0.44f, 1}, .opacity = 1, .radius = 8,
        }));
    }
    return pane;
}

static void append(gallery *demo, sulfur_pane *parent, sulfur_pane *child, sulfur_layout_item item)
{
    keep(demo, sulfur_pane_insert_pane(parent, child, sulfur_pane_child_count(parent), &item));
}

static sulfur_ui_control *label(gallery *demo, sulfur_pane *pane, const char *text, double size)
{
    sulfur_ui_button *button = NULL;
    keep(demo, sulfur_ui_button_create(demo->ui, &button));
    sulfur_ui_control *control = sulfur_ui_button_control(button);
    sulfur_ui_style style;
    sulfur_ui_style_init(&style, SULFUR_UI_STYLE_FLAT);
    style.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
        .fields = SULFUR_UI_STYLE_FONT_SIZE | SULFUR_UI_STYLE_PADDING,
        .values = {.font_size = size, .padding_x = 4, .padding_y = 1},
    };
    keep(demo, sulfur_ui_control_set_text(control, text));
    keep(demo, sulfur_ui_control_set_style(control, &style));
    keep(demo, sulfur_ui_control_set_alignment(control, SULFUR_UI_ALIGN_START, SULFUR_UI_ALIGN_CENTER));
    keep(demo, sulfur_ui_control_set_accepts_input(control, false));
    keep(demo, sulfur_ui_control_set_hit_testable(control, false));
    keep(demo, sulfur_pane_insert_control(pane, control, sulfur_pane_child_count(pane), &(sulfur_layout_item){
        .width = {SULFUR_LAYOUT_SIZE_FILL, 1},
    }));
    return control;
}

static void setup(gallery *demo)
{
    const sulfur_graphics_color clear = {0};
    const sulfur_graphics_color card = {0.13f, 0.19f, 0.24f, 1};
    const sulfur_graphics_color chart = {0.06f, 0.12f, 0.17f, 1};
    sulfur_pane_layout column = {
        .mode = SULFUR_PANE_LAYOUT_COLUMN, .horizontal = SULFUR_LAYOUT_STRETCH_X, .gap = 6,
        .padding = {8, 6, 8, 6},
    };
    const sulfur_layout_item fill = {.width = {SULFUR_LAYOUT_SIZE_FILL, 1},
        .height = {SULFUR_LAYOUT_SIZE_FILL, 1}};
    if (demo->window != NULL) {
        keep(demo, sulfur_window_get_default_pane(demo->window, &demo->root));
        keep(demo, sulfur_pane_set_layout(demo->root, &column));
        keep(demo, sulfur_pane_set_appearance(demo->root, &(sulfur_pane_appearance){
            .background = backdrop, .opacity = 1}));
    } else {
        demo->root = new_pane(demo, column, clear);
    }
    sulfur_ui_control *title = label(demo, demo->root, "Pane decorations", 24);
    sulfur_ui_style shadowed;
    sulfur_ui_style_init(&shadowed, SULFUR_UI_STYLE_FLAT);
    shadowed.states[SULFUR_UI_VISUAL_NORMAL] = (sulfur_ui_style_override){
        .fields = SULFUR_UI_STYLE_FONT_SIZE | SULFUR_UI_STYLE_PADDING | SULFUR_UI_STYLE_TEXT_SHADOW,
        .values = {.font_size = 24, .padding_x = 4, .padding_y = 1,
            .text_shadow = {.color = {0, 0, 0, .8f}, .offset_x = 2, .offset_y = 2, .blur = 4}},
    };
    keep(demo, sulfur_ui_control_set_style(title, &shadowed));
    label(demo, demo->root, "Select a tab, drag either divider, or scroll the signal viewport.", 13);
    sulfur_pane *body = new_pane(demo, (sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_ROW, .gap = 4}, clear);
    append(demo, demo->root, body, fill);
    demo->footer = label(demo, demo->root, "Persistent footer · scrollbars affect the viewport only", 14);

    sulfur_pane *workspace = new_pane(demo, (sulfur_pane_layout){
        .min_width = 245, .padding = {5, 5, 5, 5}, .border = {1, 1, 1, 1},
    }, card);
    column.min_width = 138;
    column.max_width = 278;
    sulfur_pane *inspect = new_pane(demo, column, card);
    append(demo, body, workspace, (sulfur_layout_item){
        .width = {SULFUR_LAYOUT_SIZE_FILL, 2.7}, .height = {SULFUR_LAYOUT_SIZE_FILL, 1},
    });
    append(demo, body, inspect, fill);
    label(demo, inspect, "Inspector", 19);
    label(demo, inspect, "Width limited to 138–278", 13);
    label(demo, inspect, "Drag divider to resize", 13);
    label(demo, inspect, "Home / End collapse", 13);
    label(demo, inspect, "Space restores", 13);
    keep(demo, sulfur_ui_splitter_create(demo->ui, workspace, inspect, &(sulfur_ui_splitter_configuration){
        .thickness = 6, .hit_size = 18, .keyboard_step = 12, .collapsible = true, .resettable = true,
    }, &demo->horizontal));
    keep(demo, sulfur_svg_load_memory(artwork_svg, sizeof artwork_svg - 1U, &demo->artwork));
    keep(demo, sulfur_ui_control_set_skin_svg(sulfur_ui_splitter_control(demo->horizontal),
        &(sulfur_ui_artwork){.layer = SULFUR_UI_ARTWORK_INDICATOR}, demo->artwork));

    sulfur_pane *signals = new_pane(demo, (sulfur_pane_layout){.mode = SULFUR_PANE_LAYOUT_COLUMN, .gap = 4}, clear);
    demo->notes = new_pane(demo, column, card);
    label(demo, demo->notes, "Notes", 20);
    label(demo, demo->notes, "The signal pane retains its scroll position.", 14);
    keep(demo, sulfur_ui_tabs_create(demo->ui, workspace, &(sulfur_ui_tabs_configuration){
        .edge = SULFUR_UI_PANE_TOP, .strip_size = 37, .drag_reorder = true,
    }, &demo->outer_tabs));
    keep(demo, sulfur_ui_tabs_insert(demo->outer_tabs, signals, 0, &(sulfur_ui_tab_configuration){
        .label = "Signals", .icon = demo->artwork,
    }));
    keep(demo, sulfur_ui_tabs_insert(demo->outer_tabs, demo->notes, 1, &(sulfur_ui_tab_configuration){
        .label = "Notes", .closable = true,
    }));
    sulfur_pane *details = new_pane(demo, (sulfur_pane_layout){.min_height = 115, .padding = {3, 3, 3, 3}}, clear);
    column.min_width = 0;
    column.max_width = 0;
    column.min_height = 58;
    column.max_height = 142;
    sulfur_pane *summary = new_pane(demo, column, card);
    label(demo, summary, "Signal range", 16);
    label(demo, summary, "Use the overlay scrollbar to inspect later frames.", 13);
    append(demo, signals, details, (sulfur_layout_item){
        .width = {SULFUR_LAYOUT_SIZE_FILL, 1}, .height = {SULFUR_LAYOUT_SIZE_FILL, 3},
    });
    append(demo, signals, summary, fill);
    keep(demo, sulfur_ui_splitter_create(demo->ui, details, summary, &(sulfur_ui_splitter_configuration){
        .thickness = 6, .hit_size = 16, .keyboard_step = 10, .preview = true, .resettable = true,
    }, &demo->vertical));
    sulfur_pane_layout graph_layout = {.preferred_width = 690, .preferred_height = 330,
        .border = {1, 1, 1, 1}, .overflow = SULFUR_LAYOUT_SCROLL};
    demo->plot = new_pane(demo, graph_layout, chart);
    if (demo->window != NULL && demo->plot != NULL) {
        keep(demo, sulfur_pane_set_retention_override(demo->plot, 1.0f));
    }
    graph_layout.preferred_width = 395;
    graph_layout.preferred_height = 250;
    demo->samples = new_pane(demo, graph_layout, chart);
    keep(demo, sulfur_ui_tabs_create(demo->ui, details, &(sulfur_ui_tabs_configuration){
        .edge = SULFUR_UI_PANE_LEFT, .strip_size = 105, .tab_length = 38,
    }, &demo->inner_tabs));
    keep(demo, sulfur_ui_tabs_insert(demo->inner_tabs, demo->plot, 0, &(sulfur_ui_tab_configuration){.label = "Waveform"}));
    keep(demo, sulfur_ui_tabs_insert(demo->inner_tabs, demo->samples, 1, &(sulfur_ui_tab_configuration){.label = "Samples"}));
    sulfur_ui_scrollbar *x = NULL;
    sulfur_ui_scrollbar *y = NULL;
    sulfur_ui_scrollbar_configuration bar = {.thickness = 13, .minimum_thumb = 24, .thumb_inset = 2,
        .step = 28, .buttons = true};
    keep(demo, sulfur_ui_scrollbar_create(demo->ui, demo->plot, false, &bar, &x));
    bar.overlay = true;
    bar.buttons = false;
    keep(demo, sulfur_ui_scrollbar_create(demo->ui, demo->plot, true, &bar, &y));
    keep(demo, sulfur_ui_control_set_skin_svg(sulfur_ui_scrollbar_control(y),
        &(sulfur_ui_artwork){.layer = SULFUR_UI_ARTWORK_THUMB, .sizing = SULFUR_UI_SKIN_NINE_SLICE,
            .nine_slice = {4, 4, 4, 4}}, demo->artwork));
    sulfur_ui_scrollbar *secondary = NULL;
    keep(demo, sulfur_ui_scrollbar_create(demo->ui, demo->samples, false, NULL, &secondary));
}

static sulfur_status draw_signal(sulfur_pane *pane, sulfur_graphics_target *target, bool waveform)
{
    if (sulfur_pane_get_parent(pane) == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_pane_information info;
    sulfur_layout_rect content;
    sulfur_pane_scroll scroll;
    sulfur_status status = sulfur_pane_get_layout_bounds(pane, NULL, &content);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_information(pane, &info);
    }
    if (status == SULFUR_STATUS_SUCCESS && !info.visible) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_pane_get_scroll(pane, &scroll);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    float old[4];
    status = sulfur_graphics_get_clip(target, old, old + 1, old + 2, old + 3);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    float x = (float)content.x;
    float y = (float)content.y;
    status = sulfur_graphics_set_clip(target, x, y, (float)content.width, (float)content.height);
    for (unsigned i = 0; i < 23 && status == SULFUR_STATUS_SUCCESS; ++i) {
        float x1 = x + 12 + (float)i * 30 - (float)scroll.x;
        float y1 = y + 14 - (float)scroll.y;
        status = sulfur_graphics_stroke_line(target, x1, y1, x1, y1 + 309, 1.0f,
            (sulfur_graphics_color){0.24f, 0.34f, 0.40f, 1});
        if (status == SULFUR_STATUS_SUCCESS && i > 0) {
            float peak = waveform ? (float)((i * i * 17) % 180) : (float)((i * 13) % 90);
            status = sulfur_graphics_fill_rounded_rect(target, x1 - 16, y1 + 190 - peak,
                15, peak + 12, 4, (sulfur_graphics_color){0.28f, 0.76f, 0.72f, 1});
        }
    }
    sulfur_status restored = sulfur_graphics_set_clip(target, old[0], old[1], old[2], old[3]);
    return status == SULFUR_STATUS_SUCCESS ? restored : status;
}

/* Drawn over the pane backgrounds and under the controls. Scrolling or resizing a viewport marks the
   interface dirty, so what this reads from the panes is always current. */
static sulfur_status draw_signals(sulfur_ui_context *ui, sulfur_graphics_target *target, float scale, void *user)
{
    (void)ui;
    (void)scale;
    const gallery *demo = user;
    sulfur_status status = draw_signal(demo->plot, target, true);
    return status == SULFUR_STATUS_SUCCESS ? draw_signal(demo->samples, target, false) : status;
}

static sulfur_status frame(gallery *demo, sulfur_graphics_target *target, sulfur_window_information info)
{
    sulfur_ui_splitter_state split = {0};
    sulfur_ui_tab_information tab = {0};
    keep(demo, sulfur_ui_splitter_get_state(demo->horizontal, &split));
    for (size_t i = 0; i < sulfur_ui_tabs_count(demo->outer_tabs) && demo->status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_ui_tab_information info_at;
        keep(demo, sulfur_ui_tabs_get_tab(demo->outer_tabs, i, &info_at));
        if (info_at.selected) {
            tab = info_at;
        }
    }
    char state[160];
    (void)snprintf(state, sizeof state, "Inspector divider %.0f (%.0f | %.0f)%s · selected tab %zu of %zu",
        split.position, split.first_size, split.second_size,
        split.collapsed ? (split.first_collapsed ? " · workspace collapsed" : " · inspector collapsed") : "",
        tab.position + 1U, sulfur_ui_tabs_count(demo->outer_tabs));
    keep(demo, sulfur_ui_control_set_text(demo->footer, state));
    sulfur_status status = demo->window == NULL ? sulfur_graphics_begin(target, width, height, 1)
        : sulfur_window_frame_begin(demo->window, &target);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (demo->window != NULL) {
        keep(demo, sulfur_ui_render_pane(demo->ui, demo->root, draw_signals, demo, NULL));
        keep(demo, sulfur_window_frame_end(demo->window));
        return demo->status;
    }
    /* An offscreen target has no pane to reuse, so the headless check draws by hand. */
    keep(demo, sulfur_graphics_clear(target, backdrop));
    for (size_t i = 0; i < demo->count && demo->status == SULFUR_STATUS_SUCCESS; ++i) {
        keep(demo, sulfur_pane_draw_background(demo->panes[i], target));
    }
    keep(demo, draw_signals(demo->ui, target, info.display_scale, demo));
    keep(demo, sulfur_ui_render(demo->ui, target, info.display_scale));
    keep(demo, sulfur_graphics_end(target));
    return demo->status;
}

static sulfur_event_flow observe(const void *payload, void *user)
{
    gallery *demo = user;
    const sulfur_ui_pane_event *event = payload;
    if (event->kind == SULFUR_UI_TAB_CLOSE_REQUESTED && event->first_pane_id == sulfur_pane_id(demo->notes)) {
        keep(demo, sulfur_ui_tabs_remove(demo->outer_tabs, event->first_pane_id));
        keep(demo, sulfur_pane_set_visible(demo->notes, false));
    }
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

int main(int argc, char **argv)
{
    bool headless = argc > 1 && strcmp(argv[1], "--headless") == 0;
    if (headless) {
        --argc;
        ++argv;
    }
    uint32_t limit = 0;
    if (!sulfur_example_frame_options(argc, argv, &limit)) {
        fputs("Usage: pane_decorations [--headless] [--frames N]\n", stderr);
        return 2;
    }
    gallery demo = {.resized = true};
    sulfur_event_context *events = NULL;
    sulfur_event_loop *loop = NULL;
    sulfur_input_context *input = NULL;
    sulfur_window_context *windows = NULL;
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_target *offscreen = NULL;
    sulfur_window_information info = {.logical_width = width, .logical_height = height, .display_scale = 1};
    keep(&demo, sulfur_event_context_create(NULL, &events));
    keep(&demo, sulfur_event_loop_create(events, NULL, &loop));
    if (headless) {
        keep(&demo, sulfur_graphics_context_create(&graphics));
        keep(&demo, sulfur_graphics_offscreen_target_create(graphics, width, height, &offscreen));
    } else {
        keep(&demo, sulfur_input_context_create(&input));
        keep(&demo, sulfur_window_context_create(&windows));
        keep(&demo, sulfur_window_attach_event_loop(windows, loop));
        keep(&demo, sulfur_window_attach_input(windows, input));
        sulfur_window_configuration config;
        sulfur_window_configuration_default(&config);
        config.title = "Sulfur Pane Decorations";
        config.width = width;
        config.height = height;
        config.min_width = 460;
        config.min_height = 330;
        keep(&demo, sulfur_window_create(windows, &config, &demo.window));
        keep(&demo, sulfur_window_get_information(demo.window, &info));
        keep(&demo, sulfur_window_context_get_graphics(windows, &graphics));
    }
    keep(&demo, sulfur_ui_context_create(&(sulfur_ui_configuration){
        .events = events, .loop = loop, .input = input, .graphics = graphics, .context_id = 1,
        .window_id = info.id, .width = info.logical_width, .height = info.logical_height,
    }, &demo.ui));
    if (demo.status == SULFUR_STATUS_SUCCESS) {
        keep(&demo, sulfur_ui_set_theme(demo.ui, SULFUR_UI_THEME_DARK));
        setup(&demo);
    }
    sulfur_event_subscription subscription;
    keep(&demo, sulfur_event_on(events, &sulfur_ui_pane_event_type, 0, observe, &demo, &subscription));
    keep(&demo, sulfur_event_on(events, &sulfur_window_event_type, 0, configured, &demo, &subscription));
    if (headless && demo.status == SULFUR_STATUS_SUCCESS) {
        keep(&demo, sulfur_pane_arrange(demo.root, (sulfur_layout_rect){0, 0, width, height}));
        keep(&demo, frame(&demo, offscreen, info));
        keep(&demo, sulfur_ui_splitter_resize(demo.horizontal, 496));
        keep(&demo, sulfur_pane_set_scroll(demo.plot, 125, 53));
        keep(&demo, frame(&demo, offscreen, info));
        size_t bytes = (size_t)width * height * 4;
        uint8_t *pixels = malloc(bytes);
        keep(&demo, pixels == NULL ? SULFUR_STATUS_ALLOCATION_FAILED
            : sulfur_graphics_target_read_rgba8(offscreen, pixels, bytes));
        if (demo.status == SULFUR_STATUS_SUCCESS && memcmp(pixels, pixels + (height / 2 * width + width / 2) * 4, 3) == 0) {
            keep(&demo, SULFUR_STATUS_INITIALIZATION_FAILED);
        }
        free(pixels);
    }
    uint32_t frames = 0;
    while (!headless && demo.status == SULFUR_STATUS_SUCCESS && !sulfur_window_should_close(demo.window)) {
        keep(&demo, sulfur_window_get_information(demo.window, &info));
        if (!info.minimized && (limit != 0 || demo.resized || sulfur_ui_is_dirty(demo.ui))) {
            if (demo.resized) {
                keep(&demo, sulfur_ui_set_region(demo.ui, info.id, 0, 0, info.logical_width, info.logical_height));
                demo.resized = false;
            }
            keep(&demo, frame(&demo, NULL, info));
            if (++frames == limit) {
                break;
            }
        }
        keep(&demo, limit != 0 && !info.minimized ? sulfur_event_loop_poll(loop) : sulfur_event_loop_wait(loop));
        keep(&demo, sulfur_event_loop_dispatch(loop, 0, NULL));
        keep(&demo, sulfur_event_loop_dispatch(loop, 0, NULL));
        keep(&demo, sulfur_ui_last_error(demo.ui));
    }
    sulfur_ui_context_destroy(demo.ui);
    sulfur_svg_destroy(demo.artwork);
    if (headless) {
        for (size_t i = demo.count; i > 0; --i) {
            sulfur_pane_destroy(demo.panes[i - 1U]);
        }
        sulfur_graphics_target_destroy(offscreen);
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
        fprintf(stderr, "Pane decorations failed: %s\n", sulfur_status_string(demo.status));
        return 1;
    }
    printf("Pane decorations rendered %u %s frames\n", headless ? 2U : frames, headless ? "offscreen" : "window");
    return 0;
}
